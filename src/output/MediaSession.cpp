// SPDX-License-Identifier: GPL-3.0-or-later
#include "output/MediaSession.h"

#include "config/BitratePlanner.h"
#include "core/Core.h"
#include "output/Recovery.h"
#include "output/Remux.h"
#include "stream/StreamSupport.h"

extern "C" {
#include <libavcodec/avcodec.h>
}

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStorageInfo>

#include <algorithm>
#include <chrono>
#include <cstring>

namespace nb {
namespace {

int64_t nowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

int64_t nowUs()
{
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

} // namespace

MediaSession::MediaSession(Mode mode, CaptureEngine *capture, AudioEngine *audio, QObject *parent)
    : QObject(parent)
    , m_mode(mode)
    , m_capture(capture)
    , m_audio(audio)
{
    m_recordMode = mode == Mode::Record;
}

MediaSession::~MediaSession()
{
    stop();
}

QString MediaSession::outputPath() const
{
    return m_outputPath;
}

MediaSession::Stats MediaSession::stats() const
{
    std::lock_guard<std::mutex> lock(m_statsMutex);
    Stats s = m_stats;
    s.bytes = m_stats.bytes;
    if (m_running.load()) {
        const int64_t paused = m_pausedMs.load()
                               + (m_paused.load() ? nowMs() - m_pausedAtMs.load() : 0);
        s.durationMs = std::max<int64_t>(0, nowMs() - m_startedMs - paused);
    }
    return s;
}

bool MediaSession::pause()
{
    if (!m_recordMode || !m_running.load() || m_paused.load())
        return false;
    m_pausedAtMs = nowMs();
    m_paused = true;
    setState(QStringLiteral("Paused"));
    logInfo(QStringLiteral("session"), QStringLiteral("recording paused"));
    return true;
}

bool MediaSession::resume()
{
    if (!m_recordMode || !m_running.load() || !m_paused.load())
        return false;
    m_pausedMs += nowMs() - m_pausedAtMs.load();
    m_pausedAtMs = 0;
    m_paused = false;
    setState(QStringLiteral("Recording"));
    logInfo(QStringLiteral("session"), QStringLiteral("recording resumed"));
    return true;
}

void MediaSession::setState(const QString &state)
{
    std::lock_guard<std::mutex> lock(m_statsMutex);
    m_stats.state = state;
}

QString MediaSession::streamUrl(const StreamSettings &stream, QString *error)
{
    QString base = StreamSupport::serverUrlFor(stream);
    if (base.isEmpty()) {
        if (error)
            *error = QStringLiteral("Enter the RTMP server address.");
        return {};
    }
    if (!StreamSupport::isRtmpUrl(base)) {
        if (error)
            *error = QStringLiteral("The server address must start with rtmp:// or rtmps:// and include a host.");
        return {};
    }
    const QString key = stream.streamKey.trimmed();
    if (key.isEmpty()) {
        if (error)
            *error = QStringLiteral("Enter the stream key.");
        return {};
    }
    // Keep query parameters (for example ?backup=1) on the server URL while
    // inserting the key into the path, where RTMP ingest expects it.
    QString query;
    const int q = base.indexOf(QLatin1Char('?'));
    if (q >= 0) {
        query = base.mid(q);
        base.truncate(q);
    }
    while (base.endsWith(QLatin1Char('/')))
        base.chop(1);
    return base + QLatin1Char('/') + key + query;
}

bool MediaSession::start(const AppSettings &settingsIn, QString *error)
{
    if (m_running)
        return false;
    AppSettings settings = settingsIn;
    settings.sanitize();
    m_settings = settings;
    m_lastError.clear();
    m_dropped = 0;
    m_encoded = 0;
    m_encoderLag = 0;
    m_networkDropped = 0;
    m_targetKbps = 0;
    m_writeEmaMs = 0.0;
    m_writeJitterMs = 0.0;
    m_part = 1;
    m_paused = false;
    m_pausedMs = 0;
    m_pausedAtMs = 0;

    if (!m_capture || !m_capture->running()) {
        if (error)
            *error = QStringLiteral("The capture source is not running yet.");
        return false;
    }

    if (!m_recordMode) {
        QString validationError;
        if (!StreamSupport::validateStream(settings, HardwareCaps::cached(), true,
                                           &validationError, nullptr)) {
            if (error)
                *error = validationError;
            m_lastError = validationError;
            setState(QStringLiteral("Error"));
            return false;
        }
    }

    const VideoSettings &video =
        m_recordMode ? settings.recordingVideo : settings.streamingVideo;
    m_fps = std::max(1, video.fps);
    m_audioKind = m_recordMode ? AudioProfileKind::Recording : AudioProfileKind::Streaming;
    const AudioProfile &audioProfile = m_recordMode ? settings.recordingAudio : settings.streamingAudio;
    m_audioTrackIndices.clear();
    if (m_recordMode) {
        const int count = std::clamp(audioProfile.trackCount, 1, 4);
        for (int i = 0; i < count && i < audioProfile.tracks.size(); ++i) {
            const TrackSelection &t = audioProfile.tracks.at(i);
            if (t.enabled && (t.desktop || t.mic || t.apps || !t.appNames.isEmpty()))
                m_audioTrackIndices.push_back(i);
        }
        if (m_audioTrackIndices.empty())
            m_audioTrackIndices.push_back(0);
    } else {
        m_audioTrackIndices.push_back(0);
    }
    m_audioTrackCount = int(m_audioTrackIndices.size());
    m_remuxMp4 = m_recordMode && settings.container == QStringLiteral("mp4")
                 && audioProfile.audioCodec != QStringLiteral("opus");

    // ---------------------------------------------------------- output target
    if (m_recordMode) {
        const QString dir = settings.recordingsDir;
        if (!ensureDir(dir)) {
            if (error)
                *error = QStringLiteral("Cannot create the recordings folder %1").arg(dir);
            return false;
        }
        const QString base = recordingBaseName(settings, video);
        QString path = dir + QLatin1Char('/') + base + QStringLiteral(".mkv");
        for (int n = 2; QFileInfo::exists(path); ++n)
            path = dir + QLatin1Char('/') + base + QLatin1Char('_') + QString::number(n)
                   + QStringLiteral(".mkv");
        m_basePath = path;
        m_outputPath = m_basePath;
    } else {
        QString urlError;
        const QString url = streamUrl(settings.stream, &urlError);
        if (url.isEmpty()) {
            if (error)
                *error = urlError;
            return false;
        }
        m_outputPath = url;
        setState(QStringLiteral("Connecting"));
    }

    // ---------------------------------------------------------------- encoder
    VideoSettings streamVideo = video;
    if (!m_recordMode) {
        // Automatic is adaptive CBR: the encoder gets a concrete target that
        // the engine may update when the measured network needs it. Quality
        // and HEVC are never coerced here; validation already rejected them.
        if (streamVideo.mode == BitrateMode::Auto) {
            m_targetKbps = StreamSupport::targetKbpsFor(settings);
            streamVideo.mode = BitrateMode::Cbr;
            streamVideo.bitrateKbps = m_targetKbps;
            streamVideo.minBitrateKbps = 0;
            streamVideo.maxBitrateKbps = 0;
        } else {
            m_targetKbps = streamVideo.bitrateKbps;
        }
    }
    if (!m_video.open(streamVideo, HardwareCaps::cached(), error)) {
        const QString message = error ? *error : QStringLiteral("The video encoder could not be opened.");
        m_lastError = message;
        setState(QStringLiteral("Error"));
        if (!m_recordMode) {
            std::lock_guard<std::mutex> lock(m_statsMutex);
            m_stats.error = message;
            m_stats.errorKind = StreamSupport::classifyError(message);
        }
        return false;
    }
    m_statsMutex.lock();
    m_stats.encoder = m_video.info().encoder;
    m_stats.pixelFormat = m_video.info().pixFmt;
    m_stats.size = QSize(m_video.info().width, m_video.info().height);
    m_stats.note = m_video.info().note;
    m_stats.audioTracks = m_audioTrackCount;
    m_stats.error.clear();
    m_stats.parts = 1;
    m_statsMutex.unlock();

    // -------------------------------------------------------------- container
    bool muxOk = false;
    QString muxError;
    if (m_recordMode)
        muxOk = m_muxer.openFile(m_outputPath, true, &muxError);
    else
        muxOk = m_muxer.openNetwork(m_outputPath, &muxError, streamVideo.codec == Codec::HEVC);
    if (!muxOk) {
        if (error)
            *error = muxError;
        m_lastError = muxError;
        if (!m_recordMode) {
            std::lock_guard<std::mutex> lock(m_statsMutex);
            m_stats.error = muxError;
            m_stats.errorKind = StreamSupport::classifyError(muxError);
        }
        m_video.close();
        setState(QStringLiteral("Error"));
        return false;
    }

    m_muxer.addVideoStream(m_video.context(), &muxError);
    m_tracks.clear();
    m_tracks.resize(size_t(m_audioTrackCount));
    for (int i = 0; i < m_audioTrackCount; ++i) {
        auto enc = std::make_unique<AudioEncoder>();
        const int audioIndex = m_audioTrackIndices[size_t(i)];
        QString title;
        if (m_recordMode && audioIndex < audioProfile.tracks.size()) {
            const TrackSelection &t = audioProfile.tracks.at(audioIndex);
            title = t.name.trimmed().isEmpty()
                        ? QStringLiteral("Track %1").arg(audioIndex + 1)
                        : t.name.trimmed();
        } else {
            title = QStringLiteral("Stream mix");
        }
        if (!enc->open(audioProfile.audioCodec, audioProfile.audioSampleRate,
                       audioProfile.audioChannels, audioProfile.audioBitrateKbps, &muxError)) {
            if (error)
                *error = muxError;
            m_muxer.abort();
            m_video.close();
            return false;
        }
        m_tracks[size_t(i)].encoder = std::move(enc);
        m_tracks[size_t(i)].audioIndex = audioIndex;
        m_tracks[size_t(i)].title = title;
        m_tracks[size_t(i)].streamIndex = m_muxer.addAudioStream(
            m_tracks[size_t(i)].encoder->context(), &muxError, title);
    }
    if (!m_muxer.writeHeader(&muxError)) {
        if (error)
            *error = muxError;
        m_muxer.abort();
        m_video.close();
        return false;
    }

    if (m_recordMode) {
        QJsonObject journal;
        journal.insert(QStringLiteral("encoder"), m_video.info().encoder);
        journal.insert(QStringLiteral("width"), m_video.info().width);
        journal.insert(QStringLiteral("height"), m_video.info().height);
        journal.insert(QStringLiteral("fps"), m_fps);
        journal.insert(QStringLiteral("tracks"), m_audioTrackCount);
        journal.insert(QStringLiteral("audio_codec"), audioProfile.audioCodec);
        journal.insert(QStringLiteral("audio_sample_rate"), audioProfile.audioSampleRate);
        journal.insert(QStringLiteral("audio_channels"), audioProfile.audioChannels);
        journal.insert(QStringLiteral("container"), QStringLiteral("mkv"));
        writeJournal(m_outputPath, journal);
    } else {
        setState(QStringLiteral("Live"));
    }

    m_startedMs = nowMs();
    m_bitrateWindowMs = m_startedMs;
    m_bitrateWindowBytes = 0;
    m_totalWindowBytes = 0;
    m_audioWindowBytes = 0;
    {
        std::lock_guard<std::mutex> lock(m_statsMutex);
        m_stats = Stats{};
        m_stats.running = true;
        m_stats.encoder = m_video.info().encoder;
        m_stats.pixelFormat = m_video.info().pixFmt;
        m_stats.size = QSize(m_video.info().width, m_video.info().height);
        m_stats.note = m_video.info().note;
        m_stats.audioTracks = m_audioTrackCount;
        m_stats.path = m_outputPath;
        m_stats.targetKbps = m_recordMode ? 0 : m_targetKbps;
        m_stats.state = m_recordMode ? QStringLiteral("Recording") : QStringLiteral("Live");
    }

    m_sink = m_capture->addSink(m_recordMode ? QStringLiteral("recorder")
                                             : QStringLiteral("streamer"));
    // Encoder and container setup takes time; the mixer keeps filling the bus.
    // Clear it here so the file starts at the first frame, not with pre-roll.
    if (m_audio)
        m_audio->clear(m_audioKind);
    m_running = true;
    m_videoThread = std::thread([this]() { runVideo(); });
    m_audioThread = std::thread([this]() { runAudio(); });

    logInfo(QStringLiteral("session"),
            QStringLiteral("%1 started: %2 %3x%4 %5fps, %6 audio track(s)")
                .arg(m_recordMode ? QStringLiteral("recording") : QStringLiteral("stream"))
                .arg(m_video.info().encoder)
                .arg(m_video.info().width)
                .arg(m_video.info().height)
                .arg(m_fps)
                .arg(m_audioTrackCount));
    return true;
}

void MediaSession::runVideo()
{
    int64_t startNs = 0;
    int64_t lastPtsUs = -1;
    int64_t nextRecordSourceNs = 0;
    int64_t nextDiskCheckMs = nowMs() + 1000;
    const int64_t frameIntervalUs = 1'000'000 / std::max(1, m_fps);
    const int64_t sourceIntervalNs = 1'000'000'000LL / std::max(1, m_fps);
    const int64_t streamStartUs = nowUs();

    while (m_running.load()) {
        if (!m_sink || !m_sink->wait(100))
            continue;
        FramePtr frame = m_sink->take();
        if (!frame)
            continue;
        if (!m_running.load())
            break;
        if (m_paused.load())
            continue; // keep the capture warm, write no frames

        if (m_recordMode && nowMs() >= nextDiskCheckMs) {
            nextDiskCheckMs = nowMs() + 1000;
            qint64 freeBytes = -1;
            const QStorageInfo storage(m_settings.recordingsDir);
            if (storage.isValid())
                freeBytes = storage.bytesAvailable();
            // A test can point this at a file containing a byte count to
            // exercise the low-disk path without filling a real disk.
            const QByteArray overridePath = qgetenv("NEBULA_TEST_DISK_FREE_FILE");
            if (!overridePath.isEmpty()) {
                QFile f(QString::fromLocal8Bit(overridePath));
                if (f.open(QIODevice::ReadOnly)) {
                    bool ok = false;
                    const qint64 value = QString::fromLatin1(f.readAll()).trimmed().toLongLong(&ok);
                    if (ok && value >= 0)
                        freeBytes = value;
                }
            }
            const qint64 reserve = 64LL * 1024 * 1024;
            if (freeBytes >= 0 && freeBytes < reserve) {
                const QString msg = QStringLiteral("No space left for recording: the disk is full or has less than 64 MB free.");
                QMetaObject::invokeMethod(this, [this, msg]() { fail(msg); }, Qt::QueuedConnection);
                break;
            }
        }

        int64_t ptsUs = 0;
        if (m_recordMode) {
            // The shared capture can run faster than this recording (for example
            // 120 FPS capture while recording at 30). Keep only the frames for
            // this output frame rate; timestamps stay on the real capture clock,
            // so audio stays in sync and the file reports the configured FPS.
            if (nextRecordSourceNs > 0
                && frame->ptsNs + sourceIntervalNs / 8 < nextRecordSourceNs)
                continue;
            nextRecordSourceNs = frame->ptsNs + sourceIntervalNs;
            if (startNs == 0)
                startNs = frame->ptsNs;
            ptsUs = (frame->ptsNs - startNs) / 1000 - m_pausedMs.load() * 1000;
            if (ptsUs <= lastPtsUs)
                ptsUs = lastPtsUs + 1;
        } else {
            const int64_t elapsedUs = nowUs() - streamStartUs;
            const int64_t targetFrames = elapsedUs / frameIntervalUs;
            if (m_encoded.load() >= targetFrames)
                continue; // capture is ahead of the stream frame rate
            ptsUs = m_encoded.load() * frameIntervalUs;
        }
        lastPtsUs = ptsUs;
        m_lastVideoPtsUs.store(ptsUs);

        std::vector<AVPacket *> packets;
        QString err;
        const int64_t encodeStartedUs = nowUs();
        if (!m_video.encode(*frame, ptsUs, packets, &err)) {
            QMetaObject::invokeMethod(this, [this, err]() { fail(err); }, Qt::QueuedConnection);
            break;
        }
        if (!m_recordMode) {
            const double encodeMs = double(nowUs() - encodeStartedUs) / 1000.0;
            const double frameMs = 1000.0 / std::max(1, m_fps);
            if (encodeMs > frameMs * 1.5)
                ++m_encoderLag;
        }
        ++m_encoded;
        if (!writeVideoPackets(packets)) {
            break;
        }
        if (m_recordMode && !rotateIfNeeded())
            break;
    }
}

void MediaSession::runAudio()
{
    std::vector<float> buffer(size_t(4800) * 2);
    const int64_t startMs = nowMs();
    int64_t lastDataMs = startMs;

    while (m_running.load()) {
        if (m_paused.load()) {
            // Throw away audio produced during the pause so it does not arrive
            // as a burst after resume.
            for (const int audioIndex : m_audioTrackIndices) {
                while (m_audio->available(m_audioKind, audioIndex) > 0) {
                    const int got = m_audio->read(m_audioKind, audioIndex, buffer.data(), 4800);
                    if (got <= 0)
                        break;
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }
        bool gotData = false;
        for (int t = 0; t < int(m_tracks.size()); ++t) {
            std::vector<AVPacket *> packets;
            const int audioIndex = m_tracks[size_t(t)].audioIndex;
            while (m_running.load() && !m_paused.load()) {
                const int avail = m_audio->available(m_audioKind, audioIndex);
                if (avail <= 0)
                    break;
                const int take = std::min(avail, 4800);
                const int got = m_audio->read(m_audioKind, audioIndex, buffer.data(), take);
                if (got <= 0)
                    break;
                // A pause or stop can arrive while the chunk is read. Drop it so
                // the file ends on the boundary instead of 100 ms later.
                if (!m_running.load() || m_paused.load())
                    break;
                AudioEncoder *enc = m_tracks[size_t(t)].encoder.get();
                if (!enc)
                    break;
                enc->feed(buffer.data(), got, packets);
                m_tracks[size_t(t)].producedSamples += got;
                gotData = true;
            }
            if (!packets.empty() && !writeAudioPackets(t, packets))
                return;
        }
        if (gotData)
            lastDataMs = nowMs();

        // Keep audio locked to the wall clock even when nothing is playing.
        const int64_t elapsedSamples =
            (nowMs() - startMs - m_pausedMs.load()) * (AudioEngine::kSampleRate / 1000);
        if (elapsedSamples > 9600) {
            for (int t = 0; t < int(m_tracks.size()); ++t) {
                int64_t deficit = elapsedSamples - m_tracks[size_t(t)].producedSamples;
                while (deficit > 2048) {
                    const int pad = 1024;
                    std::vector<AVPacket *> packets;
                    std::vector<float> silence(size_t(pad) * 2, 0.0f);
                    m_tracks[size_t(t)].encoder->feed(silence.data(), pad, packets);
                    m_tracks[size_t(t)].producedSamples += pad;
                    deficit -= pad;
                    if (!packets.empty() && !writeAudioPackets(t, packets))
                        return;
                }
            }
        }
        Q_UNUSED(lastDataMs);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    // The last read may have been dropped at the boundary. Pad to the active
    // wall clock so every track matches the recording length.
    int64_t elapsedSamples =
        (nowMs() - startMs - m_pausedMs.load()) * (AudioEngine::kSampleRate / 1000);
    const int64_t videoEndUs = m_lastVideoPtsUs.load();
    if (videoEndUs > 0) {
        const int64_t videoSamples =
            (videoEndUs + 1'000'000 / std::max(1, m_fps)) * (AudioEngine::kSampleRate / 1000)
            / 1000;
        elapsedSamples = std::min(elapsedSamples, videoSamples);
    }
    std::vector<float> silence(size_t(1024) * 2, 0.0f);
    for (int t = 0; t < int(m_tracks.size()); ++t) {
        auto &track = m_tracks[size_t(t)];
        std::vector<AVPacket *> packets;
        while (track.producedSamples + 1024 <= elapsedSamples) {
            track.encoder->feed(silence.data(), 1024, packets);
            track.producedSamples += 1024;
        }
        if (!packets.empty() && !writeAudioPackets(t, packets))
            break;
    }
}

bool MediaSession::writeVideoPackets(std::vector<AVPacket *> &packets)
{
    if (packets.empty())
        return true;
    const AVRational tb = m_video.context() ? m_video.context()->time_base : AVRational{1, 1000000};
    std::lock_guard<std::mutex> lock(m_outputMutex);
    for (AVPacket *pkt : packets) {
        const int size = pkt->size;
        QString err;
        const int64_t writeStarted = nowUs();
        const bool written = m_muxer.writePacket(pkt, tb, 0, &err);
        const double writeMs = double(nowUs() - writeStarted) / 1000.0;
        if (!written) {
            packets.clear();
            if (!m_recordMode) {
                ++m_networkDropped;
                std::lock_guard<std::mutex> statsLock(m_statsMutex);
                m_stats.networkDroppedFrames = m_networkDropped.load();
                m_stats.errorKind = StreamSupport::classifyError(err);
            }
            QMetaObject::invokeMethod(this, [this, err]() { fail(err); }, Qt::QueuedConnection);
            return false;
        }
        {
            std::lock_guard<std::mutex> statsLock(m_statsMutex);
            m_stats.bytes += size;
            m_stats.encodedFrames = m_encoded.load();
            m_stats.captureDroppedFrames = int(m_sink ? m_sink->dropped() : 0);
            m_stats.encoderLagFrames = m_encoderLag.load();
            m_stats.networkDroppedFrames = m_networkDropped.load();
            m_stats.droppedFrames = m_stats.captureDroppedFrames + m_stats.encoderDroppedFrames
                                    + m_stats.networkDroppedFrames + m_stats.encoderLagFrames;
            m_stats.encodeMs = m_video.lastFrameMs();
            if (!m_recordMode) {
                m_writeEmaMs = m_writeEmaMs <= 0.0 ? writeMs : m_writeEmaMs * 0.85 + writeMs * 0.15;
                m_writeJitterMs = m_writeJitterMs * 0.85
                                  + std::abs(writeMs - m_writeEmaMs) * 0.15;
                const double frameMs = 1000.0 / std::max(1, m_fps);
                double stability = 100.0 - m_writeJitterMs * 4.0;
                if (writeMs > std::max(50.0, frameMs * 2.5))
                    stability -= 25.0;
                if (m_networkDropped.load() > 0)
                    stability -= 20.0;
                m_stats.writeMs = writeMs;
                m_stats.networkStability = std::clamp(stability, 0.0, 100.0);
            }
            const int64_t now = nowMs();
            m_bitrateWindowBytes += size;
            m_totalWindowBytes += size;
            if (now - m_bitrateWindowMs >= 500) {
                const int64_t dt = std::max<int64_t>(1, now - m_bitrateWindowMs);
                m_stats.videoKbps = int(m_bitrateWindowBytes * 8 / dt);
                m_stats.totalKbps = int(m_totalWindowBytes * 8 / dt);
                m_stats.audioKbps = int(m_audioWindowBytes * 8 / dt);
                m_stats.uploadKbps = double(m_stats.totalKbps);
                m_bitrateWindowBytes = 0;
                m_totalWindowBytes = 0;
                m_audioWindowBytes = 0;
                m_bitrateWindowMs = now;
            }
            const double seconds =
                std::max(0.001, double(now - m_startedMs - m_pausedMs.load()) / 1000.0);
            m_stats.fps = double(m_encoded.load()) / seconds;
            m_stats.durationMs = now - m_startedMs - m_pausedMs.load();
            m_stats.path = m_outputPath;
        }
    }
    packets.clear();
    return true;
}

bool MediaSession::writeAudioPackets(int track, std::vector<AVPacket *> &packets)
{
    if (packets.empty())
        return true;
    if (track < 0 || track >= int(m_tracks.size())) {
        for (AVPacket *p : packets)
            av_packet_free(&p);
        packets.clear();
        return true;
    }
    const int index = m_tracks[size_t(track)].streamIndex;
    if (index < 0) {
        for (AVPacket *p : packets)
            av_packet_free(&p);
        packets.clear();
        return true;
    }
    std::lock_guard<std::mutex> lock(m_outputMutex);
    for (AVPacket *pkt : packets) {
        const int size = pkt->size;
        QString err;
        const int rate = m_tracks[size_t(track)].encoder
                             ? m_tracks[size_t(track)].encoder->sampleRate()
                             : 48000;
        if (!m_muxer.writePacket(pkt, AVRational{1, rate}, index, &err)) {
            packets.clear();
            if (!m_recordMode) {
                ++m_networkDropped;
                std::lock_guard<std::mutex> statsLock(m_statsMutex);
                m_stats.networkDroppedFrames = m_networkDropped.load();
                m_stats.errorKind = StreamSupport::classifyError(err);
            }
            QMetaObject::invokeMethod(this, [this, err]() { fail(err); }, Qt::QueuedConnection);
            return false;
        }
        std::lock_guard<std::mutex> statsLock(m_statsMutex);
        m_stats.bytes += size;
        m_totalWindowBytes += size;
        m_audioWindowBytes += size;
    }
    packets.clear();
    return true;
}

bool MediaSession::rotateIfNeeded()
{
    if (!m_recordMode || m_settings.recordingVideo.maxFileSizeMb <= 0)
        return true;
    const qint64 cap = qint64(m_settings.recordingVideo.maxFileSizeMb) * 1024 * 1024;
    const qint64 bytes = stats().bytes;
    if (bytes < cap)
        return true;
    return rotate();
}

bool MediaSession::rotate()
{
    std::lock_guard<std::mutex> lock(m_outputMutex);
    logInfo(QStringLiteral("session"), QStringLiteral("file size limit reached, starting part %1")
                                           .arg(m_part + 1));
    m_muxer.finish();
    clearJournal(m_outputPath);

    ++m_part;
    const QString next = m_basePath.left(m_basePath.size() - 4) + QStringLiteral("_part%1.mkv").arg(m_part);
    QString err;
    if (!m_muxer.openFile(next, true, &err)) {
        fail(err);
        return false;
    }
    m_muxer.addVideoStream(m_video.context(), &err);
    for (auto &track : m_tracks) {
        if (track.encoder)
            track.streamIndex = m_muxer.addAudioStream(track.encoder->context(), &err, track.title);
    }
    if (!m_muxer.writeHeader(&err)) {
        fail(err);
        return false;
    }
    m_outputPath = next;
    m_video.requestKeyframe();
    {
        std::lock_guard<std::mutex> statsLock(m_statsMutex);
        m_stats.parts = m_part;
        m_stats.path = next;
        m_stats.bytes = 0;
    }
    QJsonObject journal;
    journal.insert(QStringLiteral("encoder"), m_video.info().encoder);
    journal.insert(QStringLiteral("width"), m_video.info().width);
    journal.insert(QStringLiteral("height"), m_video.info().height);
    journal.insert(QStringLiteral("fps"), m_fps);
    journal.insert(QStringLiteral("tracks"), m_audioTrackCount);
    journal.insert(QStringLiteral("part"), m_part);
    writeJournal(m_outputPath, journal);
    return true;
}

void MediaSession::fail(const QString &message)
{
    if (!m_running.exchange(false))
        return;
    m_lastError = message;
    logError(QStringLiteral("session"), message);
    {
        std::lock_guard<std::mutex> lock(m_statsMutex);
        m_stats.error = message;
        m_stats.errorKind = m_recordMode ? QString() : StreamSupport::classifyError(message);
        m_stats.state = QStringLiteral("Error");
        m_stats.running = false;
    }
    if (m_sink)
        m_sink->wake();
    emit statsChanged();
}

void MediaSession::stop()
{
    const bool wasRunning = m_running.exchange(false);
    if (m_sink) {
        m_capture->removeSink(m_sink);
        m_sink->wake();
        m_sink.reset();
    }
    if (m_videoThread.joinable())
        m_videoThread.join();
    if (m_audioThread.joinable())
        m_audioThread.join();

    if (!m_video.isValid() && !m_muxer.context()) {
        // Nothing was started; keep the error (if any) for the caller.
        if (!m_stats.state.isEmpty() && m_stats.state != QStringLiteral("Error"))
            setState(QStringLiteral("Idle"));
        return;
    }
    if (!wasRunning && m_stats.state == QStringLiteral("Error")) {
        // The session failed on its own and was already cleaned by fail().
    }

    const bool streamBroken = !m_recordMode && !m_lastError.isEmpty();
    bool ok = true;
    QString message;
    if (streamBroken) {
        // The socket is gone. Do not flush or write a trailer over a dead
        // connection: that would block until the socket timeout.
        std::lock_guard<std::mutex> lock(m_outputMutex);
        m_muxer.abort();
        ok = false;
    } else {
        // Flush encoders into the container.
        std::vector<AVPacket *> packets;
        if (m_video.isValid()) {
            m_video.flush(packets);
            if (!packets.empty()) {
                const AVRational tb = m_video.context() ? m_video.context()->time_base
                                                        : AVRational{1, 1000000};
                std::lock_guard<std::mutex> lock(m_outputMutex);
                for (AVPacket *pkt : packets)
                    m_muxer.writePacket(pkt, tb, 0, nullptr);
                packets.clear();
            }
        }
        for (int t = 0; t < int(m_tracks.size()); ++t) {
            if (!m_tracks[size_t(t)].encoder || m_tracks[size_t(t)].streamIndex < 0)
                continue;
            std::vector<AVPacket *> audioPackets;
            m_tracks[size_t(t)].encoder->flush(audioPackets);
            std::lock_guard<std::mutex> lock(m_outputMutex);
            const int rate = m_tracks[size_t(t)].encoder
                                 ? m_tracks[size_t(t)].encoder->sampleRate()
                                 : 48000;
            for (AVPacket *pkt : audioPackets)
                m_muxer.writePacket(pkt, AVRational{1, rate}, m_tracks[size_t(t)].streamIndex, nullptr);
        }
        {
            std::lock_guard<std::mutex> lock(m_outputMutex);
            ok = m_muxer.finish();
        }
    }
    m_video.close();
    for (auto &track : m_tracks) {
        if (track.encoder)
            track.encoder->close();
    }
    m_tracks.clear();

            if (m_recordMode) {
            clearJournal(m_outputPath);
            const bool opusMkvOnly = m_settings.recordingAudio.audioCodec == QStringLiteral("opus");
            if (!m_lastError.isEmpty()) {
                ok = false;
                message = m_lastError;
            } else if (m_remuxMp4 && !opusMkvOnly) {
            const QString mp4 = m_outputPath.left(m_outputPath.size() - 4) + QStringLiteral(".mp4");
            QString remuxError;
            if (remuxFile(m_outputPath, mp4, QStringLiteral("mp4"), &remuxError)) {
                // Keep the crash-safe MKV next to the MP4 for safety.
                message = QStringLiteral("Saved %1").arg(QFileInfo(mp4).fileName());
            } else {
                ok = false;
                message = QStringLiteral("The MP4 conversion failed: %1").arg(remuxError);
            }
                    } else {
                message = QStringLiteral("Saved %1").arg(QFileInfo(m_outputPath).fileName());
                if (m_settings.remuxToMp4 && opusMkvOnly)
                    message += QStringLiteral(" (MKV only: Opus is not remuxed to MP4)");
            }
    } else {
        message = m_lastError.isEmpty() ? QStringLiteral("Stream stopped") : m_lastError;
    }

    {
        std::lock_guard<std::mutex> lock(m_statsMutex);
        m_stats.running = false;
        m_stats.durationMs = nowMs() - m_startedMs;
        m_stats.parts = m_part;
        m_stats.path = m_outputPath;
        m_stats.state = ok ? QStringLiteral("Idle") : QStringLiteral("Error");
        if (!m_lastError.isEmpty()) {
            m_stats.error = m_lastError;
            if (!m_recordMode && m_stats.errorKind.isEmpty())
                m_stats.errorKind = StreamSupport::classifyError(m_lastError);
        }
    }
    logInfo(QStringLiteral("session"),
            QStringLiteral("%1 finished: %2").arg(m_recordMode ? QStringLiteral("recording")
                                                               : QStringLiteral("stream"),
                                                  message));
    emit statsChanged();
    emit finished(ok, message);
}

} // namespace nb
