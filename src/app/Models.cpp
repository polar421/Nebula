// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/Models.h"

#include "config/BitratePlanner.h"
#include "core/Core.h"
#include "output/Recovery.h"
#include "output/RecordingIdentity.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
}

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QUrl>

#include <algorithm>

namespace nb {
namespace {

QImage decodeThumbnail(const QString &path, int width)
{
    AVFormatContext *ctx = nullptr;
    if (avformat_open_input(&ctx, path.toUtf8().constData(), nullptr, nullptr) < 0)
        return {};
    if (avformat_find_stream_info(ctx, nullptr) < 0) {
        avformat_close_input(&ctx);
        return {};
    }
    const int streamIndex = av_find_best_stream(ctx, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (streamIndex < 0) {
        avformat_close_input(&ctx);
        return {};
    }
    AVStream *stream = ctx->streams[streamIndex];
    const AVCodec *codec = avcodec_find_decoder(stream->codecpar->codec_id);
    if (!codec) {
        avformat_close_input(&ctx);
        return {};
    }
    AVCodecContext *dec = avcodec_alloc_context3(codec);
    avcodec_parameters_to_context(dec, stream->codecpar);
    if (avcodec_open2(dec, codec, nullptr) < 0) {
        avcodec_free_context(&dec);
        avformat_close_input(&ctx);
        return {};
    }

    QImage result;
    AVFrame *frame = av_frame_alloc();
    AVPacket *packet = av_packet_alloc();
    SwsContext *sws = nullptr;
    uint8_t *buffer = nullptr;
    while (result.isNull() && av_read_frame(ctx, packet) >= 0) {
        if (packet->stream_index == streamIndex) {
            if (avcodec_send_packet(dec, packet) >= 0) {
                while (avcodec_receive_frame(dec, frame) == 0) {
                    if (result.isNull()) {
                        const int w = frame->width;
                        const int h = frame->height;
                        const int outW = std::min(width, w);
                        const int outH = std::max(2, int(double(h) * outW / std::max(1, w)));
                        buffer = new uint8_t[size_t(outW) * outH * 4];
                        sws = sws_getContext(w, h, AVPixelFormat(frame->format), outW, outH,
                                             AV_PIX_FMT_RGB0, SWS_FAST_BILINEAR, nullptr, nullptr,
                                             nullptr);
                        uint8_t *dst[4] = {buffer, nullptr, nullptr, nullptr};
                        int dstStride[4] = {outW * 4, 0, 0, 0};
                        sws_scale(sws, frame->data, frame->linesize, 0, h, dst, dstStride);
                        result = QImage(buffer, outW, outH, outW * 4, QImage::Format_RGB32).copy();
                        sws_freeContext(sws);
                        sws = nullptr;
                        delete[] buffer;
                        buffer = nullptr;
                    }
                }
            }
        }
        av_packet_unref(packet);
    }
    av_packet_free(&packet);
    av_frame_free(&frame);
    avcodec_free_context(&dec);
    avformat_close_input(&ctx);
    return result;
}

} // namespace

// ------------------------------------------------------- VideoSettingsObject --
VideoSettingsObject::VideoSettingsObject(VideoSettings *target, const HardwareCaps *caps,
                                         std::function<void()> onEdit, QObject *parent)
    : QObject(parent)
    , m_v(target)
    , m_caps(caps)
    , m_onEdit(std::move(onEdit))
{
}

bool VideoSettingsObject::tenBitAvailable() const
{
    if (!m_caps || m_v->codec != Codec::HEVC)
        return false;
    if (m_v->encoder == EncoderPreference::Software)
        return m_caps->softwareTenBitAvailable(m_v->codec);
    if (m_v->encoder == EncoderPreference::Auto && !m_caps->hardwareAvailable(m_v->codec))
        return m_caps->softwareTenBitAvailable(m_v->codec);
    return m_caps->tenBitAvailable(m_v->codec);
}

bool VideoSettingsObject::hardwareAvailable() const
{
    return m_caps && m_caps->hardwareAvailable(m_v->codec);
}

QString VideoSettingsObject::codecLabel() const
{
    return codecName(m_v->codec);
}

QString VideoSettingsObject::encoderLabel() const
{
    if (!m_caps)
        return {};
    if (m_v->encoder == EncoderPreference::Software)
        return m_v->codec == Codec::HEVC ? QStringLiteral("CPU x265") : QStringLiteral("CPU x264");
    if (!hardwareAvailable())
        return m_v->codec == Codec::HEVC ? QStringLiteral("CPU x265") : QStringLiteral("CPU x264");
    return m_caps->encoderLabel(m_v->codec);
}

QString VideoSettingsObject::modeLabel() const
{
    return bitrateModeName(m_v->mode);
}

int VideoSettingsObject::colorFormatIndex() const
{
    if (m_v->tenBit)
        return 2;
    if (m_v->colorFormat == QStringLiteral("yuv420p"))
        return 1;
    return 0;
}

int VideoSettingsObject::scalingIndex() const
{
    static const QStringList scales{QStringLiteral("nearest"), QStringLiteral("bilinear"),
                                    QStringLiteral("bicubic"), QStringLiteral("lanczos")};
    return std::max(0, int(scales.indexOf(m_v->scaling)));
}

QStringList VideoSettingsObject::encoderPresetOptions() const
{
    if (m_v->encoder == EncoderPreference::Software
        || (m_v->encoder != EncoderPreference::Hardware && !hardwareAvailable())) {
        return {QStringLiteral("auto"), QStringLiteral("veryfast"), QStringLiteral("faster"),
                QStringLiteral("medium"), QStringLiteral("slow")};
    }
    return {QStringLiteral("auto"), QStringLiteral("p1"), QStringLiteral("p2"),
            QStringLiteral("p3"), QStringLiteral("p4"), QStringLiteral("p5"),
            QStringLiteral("p6"), QStringLiteral("p7")};
}

QString VideoSettingsObject::colorFormatLabel() const
{
    if (m_v->codec == Codec::H264)
        return QStringLiteral("8-bit 4:2:0");
    return m_v->tenBit ? QStringLiteral("10-bit 4:2:0") : QStringLiteral("8-bit 4:2:0");
}

QString VideoSettingsObject::scalingLabel() const
{
    if (m_v->scaling == QStringLiteral("nearest"))
        return QStringLiteral("Nearest (sharp pixels)");
    if (m_v->scaling == QStringLiteral("bicubic"))
        return QStringLiteral("Bicubic");
    if (m_v->scaling == QStringLiteral("lanczos"))
        return QStringLiteral("Lanczos (sharpest, slower)");
    return QStringLiteral("Bilinear");
}

QString VideoSettingsObject::qualityLabel() const
{
    return qualityName(m_v->quality);
}

QString VideoSettingsObject::resolutionLabel() const
{
    const int w = m_v->width;
    const int h = m_v->height;
    if (w == 1280 && h == 720)
        return QStringLiteral("720p");
    if (w == 1920 && h == 1080)
        return QStringLiteral("1080p");
    if (w == 2560 && h == 1440)
        return QStringLiteral("1440p");
    if (w == 3840 && h == 2160)
        return QStringLiteral("4K");
    return QStringLiteral("%1x%2").arg(w).arg(h);
}

int VideoSettingsObject::targetKbps() const
{
    if (m_v->mode == BitrateMode::Manual || m_v->mode == BitrateMode::Cbr
        || m_v->mode == BitrateMode::Vbr)
        return m_v->bitrateKbps;
    return BitratePlanner::autoBitrateKbps(*m_v);
}

QString VideoSettingsObject::targetBitrateText() const
{
    if (m_v->mode == BitrateMode::Quality)
        return QStringLiteral("Constant quality (CQ %1)")
            .arg(BitratePlanner::qualityValue(m_v->quality, m_v->codec, m_v->mode));
    if (m_v->mode == BitrateMode::Cbr)
        return QStringLiteral("Constant %1").arg(humanBitrate(targetKbps()));
    if (m_v->mode == BitrateMode::Vbr || m_v->mode == BitrateMode::Manual) {
        const int max = m_v->maxBitrateKbps > 0 ? m_v->maxBitrateKbps
                                                : m_v->bitrateKbps * 3 / 2;
        return QStringLiteral("%1 target, %2 max")
            .arg(humanBitrate(m_v->bitrateKbps), humanBitrate(max));
    }
    return humanBitrate(targetKbps());
}

QString VideoSettingsObject::estimateText() const
{
    const SizeEstimate e = BitratePlanner::estimate(*m_v, 192, 1);
    return humanBytes(e.bytesPerHour);
}

QString VideoSettingsObject::estimateForMinutes(int minutes) const
{
    return estimateForDuration(minutes, true);
}

QString VideoSettingsObject::estimateForDuration(int minutes, bool qualityWarning) const
{
    const qint64 bytes = BitratePlanner::bytesForDuration(*m_v, 192, 1,
                                                         std::max(1, minutes) * 60.0);
    QString text = humanBytes(bytes);
    if (qualityWarning && BitratePlanner::isQualityDriven(m_v->mode))
        text += QStringLiteral(" (estimate; quality and variable modes are not fixed)");
    return text;
}

QString VideoSettingsObject::estimateNote() const
{
    if (m_v->mode == BitrateMode::Quality)
        return QStringLiteral("Quality mode spends bits only where the picture needs them.");
    if (m_v->mode == BitrateMode::Auto)
        return QStringLiteral("Automatic bitrate from the %1 preset.").arg(qualityName(m_v->quality));
    return QStringLiteral("Target %1, bounded by the minimum and maximum.")
        .arg(humanBitrate(m_v->bitrateKbps));
}

QString VideoSettingsObject::summary() const
{
    return QStringLiteral("%1 · %2 FPS · %3")
        .arg(resolutionLabel())
        .arg(m_v->fps)
        .arg(codecLabel());
}

void VideoSettingsObject::touch()
{
    m_v->width &= ~1;
    m_v->height &= ~1;
    if (m_v->codec == Codec::H264) {
        m_v->tenBit = false;
        m_v->colorFormat.clear();
    } else if (m_v->tenBit) {
        m_v->colorFormat = QStringLiteral("p010le");
    }
    BitratePlanner::normalizeManual(*m_v);
    if (m_onEdit)
        m_onEdit();
    emit changed();
    refreshDerived();
}

void VideoSettingsObject::refreshDerived()
{
    emit changed();
}

void VideoSettingsObject::setWidth(int v)
{
    v = std::clamp(v, 320, 7680);
    if (m_v->width == v)
        return;
    m_v->width = v & ~1;
    touch();
}

void VideoSettingsObject::setHeight(int v)
{
    v = std::clamp(v, 240, 4320);
    if (m_v->height == v)
        return;
    m_v->height = v & ~1;
    touch();
}

void VideoSettingsObject::setFps(int v)
{
    v = std::clamp(v, 1, 240);
    if (m_v->fps == v)
        return;
    m_v->fps = v;
    touch();
}

void VideoSettingsObject::setCodecIndex(int v)
{
    const Codec c = v == 1 ? Codec::HEVC : Codec::H264;
    if (m_v->codec == c)
        return;
    m_v->codec = c;
    if (c == Codec::H264)
        m_v->tenBit = false;
    touch();
}

void VideoSettingsObject::setEncoderIndex(int v)
{
    const EncoderPreference e = EncoderPreference(std::clamp(v, 0, 2));
    if (m_v->encoder == e)
        return;
    m_v->encoder = e;
    touch();
}

void VideoSettingsObject::setTenBit(bool v)
{
    if (m_v->tenBit == v)
        return;
    if (v && !tenBitAvailable()) {
        emit changed();
        return;
    }
    if (v)
        m_v->codec = Codec::HEVC;
    m_v->tenBit = v;
    touch();
}

void VideoSettingsObject::setFullRange(bool v)
{
    const ColorRange r = v ? ColorRange::Full : ColorRange::Limited;
    if (m_v->range == r)
        return;
    m_v->range = r;
    touch();
}

void VideoSettingsObject::setRecordCursor(bool v)
{
    if (m_v->recordCursor == v)
        return;
    m_v->recordCursor = v;
    touch();
}

void VideoSettingsObject::setModeIndex(int v)
{
    const BitrateMode mode = BitrateMode(std::clamp(v, 0, 4));
    if (m_v->mode == mode)
        return;
    m_v->mode = mode;
    touch();
}

void VideoSettingsObject::setQualityIndex(int v)
{
    const QualityPreset p = QualityPreset(std::clamp(v, 0, 3));
    if (m_v->quality == p)
        return;
    m_v->quality = p;
    touch();
}

void VideoSettingsObject::setBitrateKbps(int v)
{
    v = std::clamp(v, 500, 200000);
    if (m_v->bitrateKbps == v)
        return;
    m_v->bitrateKbps = v;
    touch();
}

void VideoSettingsObject::setMinBitrateKbps(int v)
{
    if (m_v->minBitrateKbps == v)
        return;
    m_v->minBitrateKbps = v;
    touch();
}

void VideoSettingsObject::setMaxBitrateKbps(int v)
{
    if (m_v->maxBitrateKbps == v)
        return;
    m_v->maxBitrateKbps = v;
    touch();
}

void VideoSettingsObject::setKeyframeSeconds(int v)
{
    v = std::clamp(v, 1, 10);
    if (m_v->keyframeSeconds == v)
        return;
    m_v->keyframeSeconds = v;
    touch();
}

void VideoSettingsObject::setMaxFileSizeMb(int v)
{
    if (m_v->maxFileSizeMb == v)
        return;
    m_v->maxFileSizeMb = v;
    touch();
}

void VideoSettingsObject::setColorFormatIndex(int v)
{
    v = std::clamp(v, 0, 2);
    if (v == 2 && !tenBitAvailable()) {
        emit changed();
        return;
    }
    if (v == 2) {
        m_v->codec = Codec::HEVC;
        m_v->tenBit = true;
        m_v->colorFormat = QStringLiteral("p010le");
    } else if (v == 1) {
        m_v->tenBit = false;
        m_v->colorFormat = QStringLiteral("yuv420p");
    } else {
        m_v->colorFormat.clear();
    }
    touch();
}

void VideoSettingsObject::setScalingIndex(int v)
{
    static const QStringList scales{QStringLiteral("nearest"), QStringLiteral("bilinear"),
                                    QStringLiteral("bicubic"), QStringLiteral("lanczos")};
    const QString s = scales.value(std::clamp(v, 0, 3), QStringLiteral("bilinear"));
    if (m_v->scaling == s)
        return;
    m_v->scaling = s;
    touch();
}

void VideoSettingsObject::setEncoderPreset(const QString &v)
{
    const QString p = v.trimmed().toLower();
    const QString normalized = p == QStringLiteral("auto") ? QString() : p;
    if (m_v->encoderPreset == normalized)
        return;
    if (!normalized.isEmpty() && !encoderPresetOptions().contains(normalized)) {
        emit changed();
        return;
    }
    m_v->encoderPreset = normalized;
    touch();
}

void VideoSettingsObject::setCustomOptions(const QString &v)
{
    if (m_v->customOptions == v)
        return;
    m_v->customOptions = v;
    touch();
}

void VideoSettingsObject::setCropLeft(int v)
{
    v = std::clamp(v, 0, 45);
    if (m_v->cropLeft == v)
        return;
    m_v->cropLeft = v;
    if (m_v->cropLeft + m_v->cropRight > 90)
        m_v->cropRight = std::max(0, 90 - m_v->cropLeft);
    touch();
}

void VideoSettingsObject::setCropTop(int v)
{
    v = std::clamp(v, 0, 45);
    if (m_v->cropTop == v)
        return;
    m_v->cropTop = v;
    if (m_v->cropTop + m_v->cropBottom > 90)
        m_v->cropBottom = std::max(0, 90 - m_v->cropTop);
    touch();
}

void VideoSettingsObject::setCropRight(int v)
{
    v = std::clamp(v, 0, 45);
    if (m_v->cropRight == v)
        return;
    m_v->cropRight = v;
    if (m_v->cropLeft + m_v->cropRight > 90)
        m_v->cropLeft = std::max(0, 90 - m_v->cropRight);
    touch();
}

void VideoSettingsObject::setCropBottom(int v)
{
    v = std::clamp(v, 0, 45);
    if (m_v->cropBottom == v)
        return;
    m_v->cropBottom = v;
    if (m_v->cropTop + m_v->cropBottom > 90)
        m_v->cropTop = std::max(0, 90 - m_v->cropBottom);
    touch();
}

void VideoSettingsObject::setAspectRatio(const QString &v)
{
    static const QStringList aspects{QStringLiteral("source"), QStringLiteral("16:9"),
                                     QStringLiteral("16:10"), QStringLiteral("4:3"),
                                     QStringLiteral("1:1"), QStringLiteral("21:9")};
    const QString a = v.trimmed().toLower();
    if (!aspects.contains(a) || m_v->aspectRatio == a)
        return;
    m_v->aspectRatio = a;
    touch();
}

void VideoSettingsObject::setResolution(int width, int height)
{
    m_v->width = std::clamp(width, 320, 7680) & ~1;
    m_v->height = std::clamp(height, 240, 4320) & ~1;
    touch();
}

void VideoSettingsObject::applyQualityPreset(int preset)
{
    m_v->quality = QualityPreset(std::clamp(preset, 0, 3));
    m_v->mode = BitrateMode::Quality;
    touch();
}

// ------------------------------------------------------- AudioProfileObject --
AudioProfileObject::AudioProfileObject(AudioProfile *target, bool allowTracks,
                                       std::function<void()> onEdit, QObject *parent)
    : QObject(parent)
    , m_a(target)
    , m_allowTracks(allowTracks)
    , m_onEdit(std::move(onEdit))
{
}

void AudioProfileObject::touch()
{
    if (m_onEdit)
        m_onEdit();
    emit changed();
}

int AudioProfileObject::micChannelIndex() const
{
    static const QStringList modes{QStringLiteral("stereo"), QStringLiteral("mono"),
                                   QStringLiteral("left"), QStringLiteral("right")};
    return std::max(0, int(modes.indexOf(m_a->micChannel)));
}

QVariantList AudioProfileObject::tracks() const
{
    QVariantList list;
    for (int i = 0; i < std::clamp(m_a->trackCount, 1, 4); ++i) {
        const TrackSelection &t = m_a->tracks[std::min(i, 3)];
        QVariantMap m;
        m["desktop"] = t.desktop;
        m["mic"] = t.mic;
        m["apps"] = t.apps;
        m["name"] = t.name;
        m["enabled"] = t.enabled;
        m["volume"] = t.volume;
        m["muted"] = t.muted;
        m["appNames"] = t.appNames;
        m["label"] = trackListLabel(t);
        list.append(m);
    }
    return list;
}

void AudioProfileObject::setMicEnabled(bool v)
{
    if (m_a->micEnabled == v)
        return;
    m_a->micEnabled = v;
    touch();
}

void AudioProfileObject::setMicNode(const QString &v)
{
    if (m_a->micNode == v)
        return;
    m_a->micNode = v;
    touch();
}

void AudioProfileObject::setMicVolume(double v)
{
    v = std::clamp(v, 0.0, 2.0);
    if (qFuzzyCompare(m_a->micVolume, v))
        return;
    m_a->micVolume = v;
    touch();
}

void AudioProfileObject::setMicMuted(bool v)
{
    if (m_a->micMuted == v)
        return;
    m_a->micMuted = v;
    touch();
}

void AudioProfileObject::setMicMonitor(bool v)
{
    if (m_a->micMonitor == v)
        return;
    m_a->micMonitor = v;
    touch();
}

void AudioProfileObject::setMicMonitorVolume(double v)
{
    v = std::clamp(v, 0.0, 2.0);
    if (qFuzzyCompare(m_a->micMonitorVolume, v))
        return;
    m_a->micMonitorVolume = v;
    touch();
}

void AudioProfileObject::setMicGainDb(double v)
{
    v = std::clamp(v, -24.0, 24.0);
    if (qFuzzyCompare(m_a->micGainDb, v))
        return;
    m_a->micGainDb = v;
    touch();
}

void AudioProfileObject::setMicNoiseSuppression(bool v)
{
    if (m_a->micNoiseSuppression == v)
        return;
    m_a->micNoiseSuppression = v;
    touch();
}

void AudioProfileObject::setMicNoiseGateEnabled(bool v)
{
    if (m_a->micNoiseGateEnabled == v)
        return;
    m_a->micNoiseGateEnabled = v;
    touch();
}

void AudioProfileObject::setMicNoiseGateThresholdDb(double v)
{
    v = std::clamp(v, -80.0, 0.0);
    if (qFuzzyCompare(m_a->micNoiseGateThresholdDb, v))
        return;
    m_a->micNoiseGateThresholdDb = v;
    touch();
}

void AudioProfileObject::setMicCompressorEnabled(bool v)
{
    if (m_a->micCompressorEnabled == v)
        return;
    m_a->micCompressorEnabled = v;
    touch();
}

void AudioProfileObject::setMicCompressorThresholdDb(double v)
{
    v = std::clamp(v, -60.0, 0.0);
    if (qFuzzyCompare(m_a->micCompressorThresholdDb, v))
        return;
    m_a->micCompressorThresholdDb = v;
    touch();
}

void AudioProfileObject::setMicCompressorRatio(double v)
{
    v = std::clamp(v, 1.0, 20.0);
    if (qFuzzyCompare(m_a->micCompressorRatio, v))
        return;
    m_a->micCompressorRatio = v;
    touch();
}

void AudioProfileObject::setMicChannel(const QString &v)
{
    QString c = v.trimmed().toLower();
    if (c != QStringLiteral("stereo") && c != QStringLiteral("mono")
        && c != QStringLiteral("left") && c != QStringLiteral("right"))
        return;
    if (m_a->micChannel == c)
        return;
    m_a->micChannel = c;
    touch();
}

void AudioProfileObject::setMicChannelIndex(int v)
{
    static const QStringList modes{QStringLiteral("stereo"), QStringLiteral("mono"),
                                   QStringLiteral("left"), QStringLiteral("right")};
    setMicChannel(modes.value(std::clamp(v, 0, 3)));
}

void AudioProfileObject::setDesktopEnabled(bool v)
{
    if (m_a->desktopEnabled == v)
        return;
    m_a->desktopEnabled = v;
    touch();
}

void AudioProfileObject::setDesktopSink(const QString &v)
{
    if (m_a->desktopSink == v)
        return;
    m_a->desktopSink = v;
    touch();
}

void AudioProfileObject::setDesktopVolume(double v)
{
    v = std::clamp(v, 0.0, 2.0);
    if (qFuzzyCompare(m_a->desktopVolume, v))
        return;
    m_a->desktopVolume = v;
    touch();
}

void AudioProfileObject::setDesktopMuted(bool v)
{
    if (m_a->desktopMuted == v)
        return;
    m_a->desktopMuted = v;
    touch();
}

void AudioProfileObject::setAppsEnabled(bool v)
{
    if (m_a->appsEnabled == v)
        return;
    m_a->appsEnabled = v;
    touch();
}

void AudioProfileObject::setAppsFollowDefault(bool v)
{
    const AppRoutingMode mode = v ? AppRoutingMode::ExcludeSelected
                                  : AppRoutingMode::IncludeSelected;
    if (m_a->appsFollowDefault == v && m_a->appMode == mode)
        return;
    m_a->appsFollowDefault = v;
    m_a->appMode = mode;
    touch();
}

void AudioProfileObject::setAppsVolume(double v)
{
    v = std::clamp(v, 0.0, 2.0);
    if (qFuzzyCompare(m_a->appsVolume, v))
        return;
    m_a->appsVolume = v;
    touch();
}

void AudioProfileObject::setAppsMuted(bool v)
{
    if (m_a->appsMuted == v)
        return;
    m_a->appsMuted = v;
    touch();
}

void AudioProfileObject::setAppModeIndex(int v)
{
    const AppRoutingMode mode = AppRoutingMode(std::clamp(v, 0, 2));
    if (m_a->appMode == mode)
        return;
    m_a->appMode = mode;
    m_a->appsFollowDefault = mode != AppRoutingMode::IncludeSelected;
    touch();
}

void AudioProfileObject::setTrackCount(int v)
{
    v = std::clamp(v, 1, 4);
    if (m_a->trackCount == v)
        return;
    m_a->trackCount = v;
    touch();
}

void AudioProfileObject::setAudioCodec(const QString &v)
{
    QString c = v.trimmed().toLower();
    if (c != QStringLiteral("aac") && c != QStringLiteral("opus"))
        return;
    if (m_a->audioCodec == c)
        return;
    m_a->audioCodec = c;
    if (c == QStringLiteral("opus")) {
        m_a->audioSampleRate = 48000;
        m_a->audioBitrateKbps = std::max(m_a->audioBitrateKbps, 16);
    }
    touch();
}

void AudioProfileObject::setAudioCodecIndex(int v)
{
    setAudioCodec(v == 1 ? QStringLiteral("opus") : QStringLiteral("aac"));
}

void AudioProfileObject::setAudioSampleRate(int v)
{
    if (v != 44100 && v != 48000)
        return;
    if (m_a->audioCodec == QStringLiteral("opus") && v != 48000)
        return;
    if (m_a->audioSampleRate == v)
        return;
    m_a->audioSampleRate = v;
    touch();
}

void AudioProfileObject::setAudioChannels(int v)
{
    if (v != 1 && v != 2)
        return;
    if (m_a->audioChannels == v)
        return;
    m_a->audioChannels = v;
    touch();
}

void AudioProfileObject::setAudioBitrateKbps(int v)
{
    const int minKbps = m_a->audioCodec == QStringLiteral("opus") ? 16 : 32;
    v = std::clamp(v, minKbps, 512);
    if (m_a->audioBitrateKbps == v)
        return;
    m_a->audioBitrateKbps = v;
    touch();
}

void AudioProfileObject::setTrack(int index, const QString &channel, bool enabled)
{
    if (index < 0 || index > 3)
        return;
    TrackSelection &t = m_a->tracks[index];
    if (channel == QStringLiteral("desktop"))
        t.desktop = enabled;
    else if (channel == QStringLiteral("mic"))
        t.mic = enabled;
    else if (channel == QStringLiteral("apps"))
        t.apps = enabled;
    else if (channel == QStringLiteral("enabled"))
        t.enabled = enabled;
    else if (channel == QStringLiteral("muted"))
        t.muted = enabled;
    touch();
}

void AudioProfileObject::setTrackName(int index, const QString &name)
{
    if (index < 0 || index > 3)
        return;
    m_a->tracks[index].name = name.trimmed().left(48);
    touch();
}

void AudioProfileObject::setTrackVolume(int index, double volume)
{
    if (index < 0 || index > 3)
        return;
    m_a->tracks[index].volume = std::clamp(volume, 0.0, 2.0);
    touch();
}

void AudioProfileObject::setTrackApp(int index, const QString &app, bool enabled)
{
    if (index < 0 || index > 3)
        return;
    TrackSelection &t = m_a->tracks[index];
    const QString key = app.trimmed();
    if (key.isEmpty())
        return;
    const int at = t.appNames.indexOf(key, 0);
    int found = -1;
    for (int i = 0; i < t.appNames.size(); ++i)
        if (t.appNames.at(i).compare(key, Qt::CaseInsensitive) == 0)
            found = i;
    if (enabled && found < 0)
        t.appNames.append(key);
    else if (!enabled && found >= 0)
        t.appNames.removeAt(found);
    Q_UNUSED(at);
    touch();
}

bool AudioProfileObject::trackEnabled(int index, const QString &channel) const
{
    if (index < 0 || index > 3)
        return false;
    const TrackSelection &t = m_a->tracks[index];
    if (channel == QStringLiteral("desktop"))
        return t.desktop;
    if (channel == QStringLiteral("mic"))
        return t.mic;
    if (channel == QStringLiteral("enabled"))
        return t.enabled;
    if (channel == QStringLiteral("muted"))
        return t.muted;
    return t.apps;
}

QString AudioProfileObject::trackLabel(int index) const
{
    if (index < 0 || index > 3)
        return {};
    return trackListLabel(m_a->tracks[index]);
}

// ------------------------------------------------------ StreamSettingsObject --
StreamSettingsObject::StreamSettingsObject(StreamSettings *target, std::function<void()> onEdit,
                                           QObject *parent)
    : QObject(parent)
    , m_s(target)
    , m_onEdit(std::move(onEdit))
{
}

QString StreamSettingsObject::effectiveUrl() const
{
    QString base = m_s->serverUrl.trimmed();
    if (base.isEmpty())
        base = streamProviderUrl(m_s->provider);
    while (base.endsWith(QLatin1Char('/')))
        base.chop(1);
    if (base.isEmpty())
        return QString();
    return base + QLatin1Char('/') + (m_s->streamKey.trimmed().isEmpty()
                                          ? QStringLiteral("••••")
                                          : QStringLiteral("••••"));
}

void StreamSettingsObject::setProviderIndex(int v)
{
    const StreamProvider p = StreamProvider(std::clamp(v, 0, 2));
    if (m_s->provider == p)
        return;
    m_s->provider = p;
    const QVector<StreamServer> servers = streamServers(p);
    m_s->serverUrl = servers.isEmpty() ? QString() : servers.first().url;
    syncActiveFromStream(*m_s);
    if (m_onEdit)
        m_onEdit();
    emit changed();
}

void StreamSettingsObject::setServerUrl(const QString &v)
{
    if (m_s->serverUrl == v)
        return;
    m_s->serverUrl = v;
    syncActiveFromStream(*m_s);
    if (m_onEdit)
        m_onEdit();
    emit changed();
}

void StreamSettingsObject::setStreamKey(const QString &v)
{
    if (m_s->streamKey == v)
        return;
    m_s->streamKey = v;
    syncActiveFromStream(*m_s);
    if (m_onEdit)
        m_onEdit();
    emit changed();
}

void StreamSettingsObject::setPreviewEnabled(bool v)
{
    if (m_s->previewEnabled == v)
        return;
    m_s->previewEnabled = v;
    if (m_onEdit)
        m_onEdit();
    emit changed();
}

// --------------------------------------------------------- VrSettingsObject --
VrSettingsObject::VrSettingsObject(VrSettings *target, std::function<void()> onEdit, QObject *parent)
    : QObject(parent)
    , m_v(target)
    , m_onEdit(std::move(onEdit))
{
}

void VrSettingsObject::setEnabled(bool v)
{
    if (m_v->enabled == v)
        return;
    m_v->enabled = v;
    if (m_onEdit)
        m_onEdit();
    emit changed();
}

void VrSettingsObject::setAutoSwitch(bool v)
{
    if (m_v->autoSwitch == v)
        return;
    m_v->autoSwitch = v;
    if (m_onEdit)
        m_onEdit();
    emit changed();
}

void VrSettingsObject::setProfileName(const QString &v)
{
    if (m_v->profileName == v)
        return;
    m_v->profileName = v;
    if (m_onEdit)
        m_onEdit();
    emit changed();
}

void VrSettingsObject::setRecordMirrorWhileStreaming(bool v)
{
    if (m_v->recordMirrorWhileStreaming == v)
        return;
    m_v->recordMirrorWhileStreaming = v;
    if (m_onEdit)
        m_onEdit();
    emit changed();
}

void VrSettingsObject::setCaptureMode(const QString &v)
{
    const QString m = v.trimmed().toLower();
    if (m != QStringLiteral("mirror") && m != QStringLiteral("direct") && m != QStringLiteral("stereo"))
        return;
    if (m_v->captureMode == m)
        return;
    m_v->captureMode = m;
    if (m_onEdit)
        m_onEdit();
    emit changed();
}

void VrSettingsObject::setStopOnSessionEnd(bool v)
{
    if (m_v->stopOnSessionEnd == v)
        return;
    m_v->stopOnSessionEnd = v;
    if (m_onEdit)
        m_onEdit();
    emit changed();
}

void VrSettingsObject::setAutoRecoverCapture(bool v)
{
    if (m_v->autoRecoverCapture == v)
        return;
    m_v->autoRecoverCapture = v;
    if (m_onEdit)
        m_onEdit();
    emit changed();
}

void VrSettingsObject::setGameAudioRecording(bool v)
{
    if (m_v->gameAudioRecording == v)
        return;
    m_v->gameAudioRecording = v;
    if (m_onEdit)
        m_onEdit();
    emit changed();
}

void VrSettingsObject::setGameAudioStreaming(bool v)
{
    if (m_v->gameAudioStreaming == v)
        return;
    m_v->gameAudioStreaming = v;
    if (m_onEdit)
        m_onEdit();
    emit changed();
}

void VrSettingsObject::setHeadsetMicRecording(bool v)
{
    if (m_v->headsetMicRecording == v)
        return;
    m_v->headsetMicRecording = v;
    if (m_onEdit)
        m_onEdit();
    emit changed();
}

void VrSettingsObject::setHeadsetMicStreaming(bool v)
{
    if (m_v->headsetMicStreaming == v)
        return;
    m_v->headsetMicStreaming = v;
    if (m_onEdit)
        m_onEdit();
    emit changed();
}

void VrSettingsObject::setVirtualSpeakerRecording(bool v)
{
    if (m_v->virtualSpeakerRecording == v)
        return;
    m_v->virtualSpeakerRecording = v;
    if (m_onEdit)
        m_onEdit();
    emit changed();
}

void VrSettingsObject::setVirtualSpeakerStreaming(bool v)
{
    if (m_v->virtualSpeakerStreaming == v)
        return;
    m_v->virtualSpeakerStreaming = v;
    if (m_onEdit)
        m_onEdit();
    emit changed();
}

// ---------------------------------------------------- GeneralSettingsObject --
GeneralSettingsObject::GeneralSettingsObject(AppSettings *target, QString configPath,
                                             std::function<void()> onEdit, QObject *parent)
    : QObject(parent)
    , m_s(target)
    , m_configPath(std::move(configPath))
    , m_onEdit(std::move(onEdit))
{
}

QString GeneralSettingsObject::logPath() const
{
    return logFilePath();
}

void GeneralSettingsObject::setRecordingsDir(const QString &v)
{
    if (m_s->recordingsDir == v || v.trimmed().isEmpty())
        return;
    m_s->recordingsDir = v;
    if (m_onEdit)
        m_onEdit();
    emit changed();
}

void GeneralSettingsObject::setScreenshotsDir(const QString &v)
{
    if (m_s->screenshotsDir == v || v.trimmed().isEmpty())
        return;
    m_s->screenshotsDir = v;
    if (m_onEdit)
        m_onEdit();
    emit changed();
}

void GeneralSettingsObject::setMp4Copy(bool v)
{
    const QString c = v ? QStringLiteral("mp4") : QStringLiteral("mkv");
    if (m_s->container == c)
        return;
    m_s->container = c;
    if (m_onEdit)
        m_onEdit();
    emit changed();
}

void GeneralSettingsObject::setLimitPreviewFps(bool v)
{
    if (m_s->limitPreviewFps == v)
        return;
    m_s->limitPreviewFps = v;
    if (m_onEdit)
        m_onEdit();
    emit changed();
}

QString GeneralSettingsObject::filenamePreview() const
{
    return recordingBaseName(*m_s, m_s->recordingVideo) + QStringLiteral(".mkv");
}

void GeneralSettingsObject::setFilenameTemplate(const QString &v)
{
    QString t = v.trimmed();
    if (t.isEmpty() || t == m_s->filenameTemplate)
        return;
    m_s->filenameTemplate = t;
    if (m_onEdit)
        m_onEdit();
    emit changed();
}

void GeneralSettingsObject::setDateFormat(const QString &v)
{
    if (v.trimmed().isEmpty() || v == m_s->dateFormat)
        return;
    m_s->dateFormat = v.trimmed();
    if (m_onEdit)
        m_onEdit();
    emit changed();
}

void GeneralSettingsObject::setTimeFormat(const QString &v)
{
    if (v.trimmed().isEmpty() || v == m_s->timeFormat)
        return;
    m_s->timeFormat = v.trimmed();
    if (m_onEdit)
        m_onEdit();
    emit changed();
}

void GeneralSettingsObject::setLowSpaceWarningGb(int v)
{
    v = std::clamp(v, 1, 1000);
    if (m_s->lowSpaceWarningGb == v)
        return;
    m_s->lowSpaceWarningGb = v;
    if (m_onEdit)
        m_onEdit();
    emit changed();
}

void GeneralSettingsObject::setAutoCleanup(bool v)
{
    if (m_s->autoCleanup == v)
        return;
    // This flag only marks a preference. Nebula still asks before every delete.
    m_s->autoCleanup = v;
    if (m_onEdit)
        m_onEdit();
    emit changed();
}

void GeneralSettingsObject::setCleanupKeepDays(int v)
{
    v = std::clamp(v, 1, 3650);
    if (m_s->cleanupKeepDays == v)
        return;
    m_s->cleanupKeepDays = v;
    if (m_onEdit)
        m_onEdit();
    emit changed();
}

// ------------------------------------------------------------ AudioAppModel --
AudioAppModel::AudioAppModel(AudioProfile *recording, AudioProfile *streaming,
                             AudioEngine *engine, std::function<void()> onEdit, QObject *parent)
    : QAbstractListModel(parent)
    , m_recording(recording)
    , m_streaming(streaming)
    , m_engine(engine)
    , m_onEdit(std::move(onEdit))
{
    rebuild();
}

int AudioAppModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_rows.size());
}

QVariant AudioAppModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_rows.size())
        return {};
    const Row &row = m_rows.at(index.row());
    double recVolume = 1.0;
    double streamVolume = 1.0;
    bool recMuted = false;
    bool streamMuted = false;
    const bool recEnabled = m_recording
                                ? appIncludedInProfile(*m_recording, row.appName, row.nodeName,
                                                       &recVolume, &recMuted, row.appId)
                                : false;
    const bool streamEnabled = m_streaming
                                   ? appIncludedInProfile(*m_streaming, row.appName, row.nodeName,
                                                          &streamVolume, &streamMuted, row.appId)
                                   : false;
    switch (role) {
    case AppNameRole: return row.appName;
    case NodeRole: return row.nodeName;
    case DisplayRole: return row.display;
    case RecEnabledRole: return recEnabled;
    case RecVolumeRole: return recVolume;
    case StreamEnabledRole: return streamEnabled;
    case StreamVolumeRole: return streamVolume;
    case LevelRole: return m_levels.value(row.nodeName, 0.0f);
    case LiveRole: return row.live;
    case AppIdRole: return row.appId;
    case IconRole: return row.icon;
    case ProcessIdRole: return row.processId;
    case OutputRole: return row.outputSink;
    case RecMutedRole: return recMuted;
    case StreamMutedRole: return streamMuted;
    default: return {};
    }
}

QHash<int, QByteArray> AudioAppModel::roleNames() const
{
    return {
        {AppNameRole, "appName"},       {NodeRole, "nodeName"},
        {DisplayRole, "display"},       {RecEnabledRole, "recEnabled"},
        {RecVolumeRole, "recVolume"},   {StreamEnabledRole, "streamEnabled"},
        {StreamVolumeRole, "streamVolume"}, {LevelRole, "level"},
        {LiveRole, "live"},             {AppIdRole, "appId"},
        {IconRole, "icon"},             {ProcessIdRole, "processId"},
        {OutputRole, "outputSink"},     {RecMutedRole, "recMuted"},
        {StreamMutedRole, "streamMuted"},
    };
}

void AudioAppModel::setProfiles(AudioProfile *recording, AudioProfile *streaming)
{
    m_recording = recording;
    m_streaming = streaming;
    rebuild();
}

void AudioAppModel::refresh()
{
    rebuild();
}

void AudioAppModel::rebuild()
{
    QVector<Row> rows;
    QSet<QString> seen;
    if (m_engine) {
        for (const AudioNodeInfo &node : m_engine->apps()) {
            Row row;
            row.appName = node.appName.isEmpty() ? node.displayName() : node.appName;
            row.nodeName = node.nodeName;
            row.display = node.displayName();
            row.appId = node.appId;
            row.icon = node.icon;
            row.processId = node.processId;
            row.outputSink = node.sinkName;
            row.live = true;
            rows.append(row);
            seen.insert(node.nodeName);
        }
    }
    auto addSaved = [&](AudioProfile *p) {
        if (!p)
            return;
        for (const AppSelection &sel : p->apps) {
            if (sel.appName.isEmpty() && sel.nodeName.isEmpty() && sel.appId.isEmpty())
                continue;
            if (seen.contains(sel.nodeName) && !sel.nodeName.isEmpty())
                continue;
            // Show an offline application once, matched by stable id or name,
            // so a running instance is not duplicated by its saved selection.
            Row row;
            row.appName = sel.appName;
            row.nodeName = sel.nodeName;
            row.display = sel.display.isEmpty() ? sel.appName : sel.display;
            row.appId = sel.appId;
            row.icon = sel.icon;
            row.processId = sel.processId;
            row.live = false;
            bool already = false;
            for (const Row &r : std::as_const(rows)) {
                if ((!r.appId.isEmpty() && !row.appId.isEmpty()
                     && r.appId.compare(row.appId, Qt::CaseInsensitive) == 0)
                    || (!r.appName.isEmpty() && !row.appName.isEmpty()
                        && r.appName.compare(row.appName, Qt::CaseInsensitive) == 0)) {
                    already = true;
                    break;
                }
            }
            if (already)
                continue;
            rows.append(row);
            if (!sel.nodeName.isEmpty())
                seen.insert(sel.nodeName);
        }
    };
    addSaved(m_recording);
    addSaved(m_streaming);

    std::sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) {
        return QString::compare(a.display, b.display, Qt::CaseInsensitive) < 0;
    });

    beginResetModel();
    m_rows = rows;
    endResetModel();
    emit refreshed();
}

void AudioAppModel::setRecEnabled(int row, bool enabled)
{
    if (!m_recording || row < 0 || row >= m_rows.size())
        return;
    const Row &r = m_rows.at(row);
    double volume = 1.0;
    appIncludedInProfile(*m_recording, r.appName, r.nodeName, &volume, nullptr, r.appId);
    setAppSelection(*m_recording, r.appName, r.nodeName, r.display, enabled, volume,
                    r.appId, r.icon, r.processId);
    if (m_onEdit)
        m_onEdit();
    emit dataChanged(index(row), index(row), {RecEnabledRole});
}

void AudioAppModel::setStreamEnabled(int row, bool enabled)
{
    if (!m_streaming || row < 0 || row >= m_rows.size())
        return;
    const Row &r = m_rows.at(row);
    double volume = 1.0;
    appIncludedInProfile(*m_streaming, r.appName, r.nodeName, &volume, nullptr, r.appId);
    setAppSelection(*m_streaming, r.appName, r.nodeName, r.display, enabled, volume,
                    r.appId, r.icon, r.processId);
    if (m_onEdit)
        m_onEdit();
    emit dataChanged(index(row), index(row), {StreamEnabledRole});
}

void AudioAppModel::setRecVolume(int row, double volume)
{
    if (!m_recording || row < 0 || row >= m_rows.size())
        return;
    const Row &r = m_rows.at(row);
    double old = 1.0;
    const bool enabled = appIncludedInProfile(*m_recording, r.appName, r.nodeName, &old,
                                              nullptr, r.appId);
    setAppSelection(*m_recording, r.appName, r.nodeName, r.display, enabled,
                    std::clamp(volume, 0.0, 2.0), r.appId, r.icon, r.processId);
    setAppVolume(*m_recording, r.appName, r.nodeName, std::clamp(volume, 0.0, 2.0),
                 r.appId, r.display);
    if (m_onEdit)
        m_onEdit();
    emit dataChanged(index(row), index(row), {RecVolumeRole});
}

void AudioAppModel::setStreamVolume(int row, double volume)
{
    if (!m_streaming || row < 0 || row >= m_rows.size())
        return;
    const Row &r = m_rows.at(row);
    double old = 1.0;
    const bool enabled = appIncludedInProfile(*m_streaming, r.appName, r.nodeName, &old,
                                              nullptr, r.appId);
    setAppSelection(*m_streaming, r.appName, r.nodeName, r.display, enabled,
                    std::clamp(volume, 0.0, 2.0), r.appId, r.icon, r.processId);
    setAppVolume(*m_streaming, r.appName, r.nodeName, std::clamp(volume, 0.0, 2.0),
                 r.appId, r.display);
    if (m_onEdit)
        m_onEdit();
    emit dataChanged(index(row), index(row), {StreamVolumeRole});
}

void AudioAppModel::setRecMuted(int row, bool muted)
{
    if (!m_recording || row < 0 || row >= m_rows.size())
        return;
    const Row &r = m_rows.at(row);
    setAppMuted(*m_recording, r.appName, r.nodeName, muted, r.appId, r.display);
    // Keep stable metadata and the current enabled/volume values on the entry.
    double volume = 1.0;
    const bool enabled = appIncludedInProfile(*m_recording, r.appName, r.nodeName, &volume,
                                              nullptr, r.appId);
    setAppSelection(*m_recording, r.appName, r.nodeName, r.display, enabled, volume,
                    r.appId, r.icon, r.processId);
    if (m_onEdit)
        m_onEdit();
    emit dataChanged(index(row), index(row), {RecMutedRole});
}

void AudioAppModel::setStreamMuted(int row, bool muted)
{
    if (!m_streaming || row < 0 || row >= m_rows.size())
        return;
    const Row &r = m_rows.at(row);
    setAppMuted(*m_streaming, r.appName, r.nodeName, muted, r.appId, r.display);
    double v = 1.0;
    appIncludedInProfile(*m_streaming, r.appName, r.nodeName, &v, nullptr, r.appId);
    setAppSelection(*m_streaming, r.appName, r.nodeName, r.display,
                    appIncludedInProfile(*m_streaming, r.appName, r.nodeName, nullptr, nullptr,
                                         r.appId),
                    v, r.appId, r.icon, r.processId);
    if (m_onEdit)
        m_onEdit();
    emit dataChanged(index(row), index(row), {StreamMutedRole});
}

void AudioAppModel::updateMeters()
{
    if (!m_engine || m_rows.isEmpty())
        return;
    bool any = false;
    for (int i = 0; i < m_rows.size(); ++i) {
        const float level = m_engine->channelLevel(QStringLiteral("app:") + m_rows.at(i).nodeName);
        const float old = m_levels.value(m_rows.at(i).nodeName, 0.0f);
        if (std::abs(level - old) > 0.01f) {
            m_levels.insert(m_rows.at(i).nodeName, level);
            emit dataChanged(index(i), index(i), {LevelRole});
            any = true;
        }
    }
    Q_UNUSED(any);
}

// ------------------------------------------------------------ RecordingModel --
RecordingModel::RecordingModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

int RecordingModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_entries.size());
}

QVariant RecordingModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_entries.size())
        return {};
    const Entry &e = m_entries.at(index.row());
    switch (role) {
    case NameRole: return e.name;
    case PathRole: return e.path;
    case SizeTextRole: return humanBytes(e.size);
    case DurationTextRole:
        return e.info.durationMs > 0 ? humanDuration(e.info.durationMs / 1000)
                                     : QStringLiteral("--:--:--");
    case DateTextRole: return e.modified.toString(QStringLiteral("dd MMM yyyy · HH:mm"));
    case ResolutionRole:
        return e.info.width > 0 ? QStringLiteral("%1x%2").arg(e.info.width).arg(e.info.height)
                                : QStringLiteral("unknown");
    case CodecRole: return e.info.videoCodec.toUpper();
    case AudioTracksRole: return e.info.audioStreams;
    case ThumbnailRole:
        return QStringLiteral("image://thumb/") + QUrl::toPercentEncoding(e.path);
    case RecoveredRole: return e.recovered;
    case ExistsRole: return e.exists;
    case FpsRole: return e.info.fps > 0.0 ? QString::number(e.info.fps, 'g', 3) : QStringLiteral("--");
    case BitrateRole:
        return e.info.bitrateKbps > 0 ? humanBitrate(int(e.info.bitrateKbps))
                                      : QStringLiteral("--");
    case LocationRole: return QFileInfo(e.path).absolutePath();
    case SizeBytesRole: return double(e.size);
    case DurationSecondsRole: return double(e.info.durationMs) / 1000.0;
    case ModifiedRole: return e.modified.toString(Qt::ISODate);
    case MetadataRole:
        return QStringLiteral("%1 · %2x%3 · %4 FPS · %5 · %6 · %7 audio · %8 kbit/s")
            .arg(e.name)
            .arg(e.info.width)
            .arg(e.info.height)
            .arg(e.info.fps > 0.0 ? QString::number(e.info.fps, 'g', 3) : QStringLiteral("--"))
            .arg(e.info.videoCodec.toUpper())
            .arg(humanBytes(e.size))
            .arg(e.info.audioStreams)
            .arg(e.info.bitrateKbps);
    default: return {};
    }
}

QHash<int, QByteArray> RecordingModel::roleNames() const
{
    return {
        {NameRole, "name"},          {PathRole, "path"},
        {SizeTextRole, "sizeText"},  {DurationTextRole, "durationText"},
        {DateTextRole, "dateText"},  {ResolutionRole, "resolution"},
        {CodecRole, "codec"},        {AudioTracksRole, "audioTracks"},
        {ThumbnailRole, "thumbnail"}, {RecoveredRole, "recovered"},
        {ExistsRole, "exists"}, {FpsRole, "fps"},
        {BitrateRole, "bitrate"}, {LocationRole, "location"},
        {SizeBytesRole, "sizeBytes"}, {DurationSecondsRole, "durationSeconds"},
        {ModifiedRole, "modified"}, {MetadataRole, "metadata"},
    };
}

void RecordingModel::refresh(const QString &dir)
{
    m_dir = dir;
    QVector<Entry> entries;
    static const AppSettings defaults = AppSettings::defaults();
    const AppSettings &settings = m_settings ? *m_settings : defaults;
    const QFileInfoList files = QDir(dir).entryInfoList(
        {QStringLiteral("*.mkv"), QStringLiteral("*.mp4")},
        QDir::Files | QDir::NoSymLinks, QDir::Time);
    for (const QFileInfo &fi : files) {
        if (fi.isSymLink())
            continue;
        const QString path = fi.absoluteFilePath();
        const RecordingIdentity identity = inspectRecordingIdentity(path, settings);
        if (!identity.recognized)
            continue;
        Entry e;
        e.path = path;
        e.name = fi.fileName();
        e.size = fi.size();
        e.modified = fi.lastModified();
        e.recovered = fi.fileName().contains(QStringLiteral("(recovered)"), Qt::CaseInsensitive);
        e.info = identity.media;
        entries.append(e);
    }
    m_all = entries;
    applyView();

    // Pre-decode a few thumbnails so the grid is not empty on first paint.
    int generated = 0;
    for (const Entry &e : std::as_const(m_entries)) {
        if (generated >= 16)
            break;
        if (m_thumbs.contains(e.path))
            continue;
        QImage img = decodeThumbnail(e.path, 480);
        if (!img.isNull()) {
            m_thumbs.insert(e.path, img);
            ++generated;
        }
    }
}

void RecordingModel::applyView()
{
    QVector<Entry> view;
    view.reserve(m_all.size());
    const QString needle = m_search.trimmed().toLower();
    for (const Entry &e : std::as_const(m_all)) {
        if (!needle.isEmpty() && !e.name.toLower().contains(needle)
            && !e.info.videoCodec.toLower().contains(needle))
            continue;
        view.append(e);
    }
    const QString field = m_sortField.toLower();
    std::stable_sort(view.begin(), view.end(), [&field](const Entry &a, const Entry &b) {
        if (field == QStringLiteral("size"))
            return a.size < b.size;
        if (field == QStringLiteral("duration"))
            return a.info.durationMs < b.info.durationMs;
        if (field == QStringLiteral("name"))
            return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
        return a.modified < b.modified;
    });
    if (m_sortDesc)
        std::reverse(view.begin(), view.end());
    beginResetModel();
    m_entries = view;
    endResetModel();
    emit refreshed();
}

void RecordingModel::setSearch(const QString &text)
{
    if (m_search == text)
        return;
    m_search = text;
    applyView();
}

void RecordingModel::setSort(const QString &field, bool descending)
{
    static const QStringList fields{QStringLiteral("date"), QStringLiteral("size"),
                                    QStringLiteral("duration"), QStringLiteral("name")};
    const QString f = field.toLower();
    m_sortField = fields.contains(f) ? f : QStringLiteral("date");
    m_sortDesc = descending;
    applyView();
}

QString RecordingModel::pathAt(int row) const
{
    if (row < 0 || row >= m_entries.size())
        return {};
    return m_entries.at(row).path;
}

int RecordingModel::rowForPath(const QString &path) const
{
    for (int i = 0; i < m_entries.size(); ++i) {
        if (m_entries.at(i).path == path)
            return i;
    }
    return -1;
}

QVariantMap RecordingModel::get(int row) const
{
    if (row < 0 || row >= m_entries.size())
        return {};
    QVariantMap map;
    const QModelIndex idx = index(row, 0);
    const auto roles = roleNames();
    for (auto it = roles.begin(); it != roles.end(); ++it)
        map.insert(QString::fromUtf8(it.value()), data(idx, it.key()));
    map.insert(QStringLiteral("row"), row);
    return map;
}

bool RecordingModel::removeAt(int row)
{
    if (row < 0 || row >= m_entries.size())
        return false;
    const QString path = m_entries.at(row).path;
    if (QFileInfo(path).isSymLink())
        return false;
    if (!QFile::remove(path))
        return false;
    QFile::remove(journalPathFor(path));
    beginRemoveRows({}, row, row);
    m_entries.removeAt(row);
    endRemoveRows();
    for (int i = 0; i < m_all.size(); ++i) {
        if (m_all.at(i).path == path) {
            m_all.removeAt(i);
            break;
        }
    }
    m_thumbs.remove(path);
    emit refreshed();
    return true;
}

QString RecordingModel::thumbnailKeyAt(int row) const
{
    if (row < 0 || row >= m_entries.size())
        return {};
    return QStringLiteral("image://thumb/") + QUrl::toPercentEncoding(m_entries.at(row).path);
}

QImage RecordingModel::thumbnail(const QString &path) const
{
    const auto it = m_thumbs.constFind(path);
    if (it != m_thumbs.constEnd())
        return it.value();
    // The image provider asks after refresh; decode on demand so a large
    // library keeps its thumbnails without blocking the first paint.
    const QImage image = decodeThumbnail(path, 480);
    if (!image.isNull())
        m_thumbs.insert(path, image);
    return image;
}

void RecordingModel::setThumbnail(const QString &path, const QImage &image)
{
    m_thumbs.insert(path, image);
}

// ----------------------------------------------------------------- LogModel --
LogModel::LogModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

int LogModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(recentLogs().size());
}

QVariant LogModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || role != Qt::DisplayRole)
        return {};
    const QStringList logs = recentLogs();
    if (index.row() >= logs.size())
        return {};
    return logs.at(logs.size() - 1 - index.row());
}

QHash<int, QByteArray> LogModel::roleNames() const
{
    return {{Qt::DisplayRole, "line"}};
}

void LogModel::refresh()
{
    beginResetModel();
    endResetModel();
}

} // namespace nb
