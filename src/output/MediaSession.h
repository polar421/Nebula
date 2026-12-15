// SPDX-License-Identifier: GPL-3.0-or-later
// One encode-and-deliver pipeline. A recording and a stream are two independent
// MediaSession objects over the same capture frame, so resolution, frame rate,
// codec, bitrate and audio mix can differ completely.
#pragma once

#include "audio/AudioEngine.h"
#include "capture/CaptureEngine.h"
#include "config/Config.h"
#include "encode/AudioEncoder.h"
#include "encode/VideoEncoder.h"
#include "output/MediaMuxer.h"

#include <QMutex>
#include <QObject>
#include <QSize>

#include <atomic>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace nb {

class MediaSession : public QObject {
    Q_OBJECT
public:
    enum class Mode { Record, Stream };

    struct Stats {
        bool running = false;
        qint64 bytes = 0;
        qint64 durationMs = 0;
        double encodeMs = 0.0;
        double fps = 0.0;
        int droppedFrames = 0;
        int encodedFrames = 0;
        int videoKbps = 0;
        // Streaming-only breakdown. droppedFrames stays the compatibility sum;
        // the UI and MCP expose each cause separately.
        int networkDroppedFrames = 0;
        int encoderDroppedFrames = 0;
        int captureDroppedFrames = 0;
        int encoderLagFrames = 0;
        int totalKbps = 0;
        int audioKbps = 0;
        int targetKbps = 0;
        double uploadKbps = 0.0;
        double networkStability = 100.0;
        double writeMs = 0.0;
        int audioTracks = 0;
        int parts = 1;
        QSize size;
        QString encoder;
        QString pixelFormat;
        QString path;
        QString note;
        QString state;
        QString error;
        QString errorKind;
    };

    MediaSession(Mode mode, CaptureEngine *capture, AudioEngine *audio,
                 QObject *parent = nullptr);
    ~MediaSession() override;

    bool start(const AppSettings &settings, QString *error);
    void stop();
    bool pause();
    bool resume();
    bool isRunning() const { return m_running.load(); }
    bool isPaused() const { return m_paused.load(); }
    Mode mode() const { return m_mode; }
    Stats stats() const;
    QString outputPath() const;

    // Provider name + key handling, also used by the UI to validate input.
    static QString streamUrl(const StreamSettings &stream, QString *error);

signals:
    void statsChanged();
    void finished(bool ok, const QString &message);

private:
    struct TrackState {
        std::unique_ptr<AudioEncoder> encoder;
        int streamIndex = -1;
        int64_t producedSamples = 0;
        int audioIndex = 0;
        QString title;
    };

    void runVideo();
    void runAudio();
    bool writeVideoPackets(std::vector<AVPacket *> &packets);
    bool writeAudioPackets(int track, std::vector<AVPacket *> &packets);
    bool rotateIfNeeded();
    bool rotate();
    void fail(const QString &message);
    void updateStats();
    void setState(const QString &state);

    Mode m_mode;
    CaptureEngine *m_capture = nullptr;
    AudioEngine *m_audio = nullptr;
    AppSettings m_settings;
    AudioProfileKind m_audioKind = AudioProfileKind::Recording;

    VideoEncoder m_video;
    MediaMuxer m_muxer;
    std::vector<TrackState> m_tracks;
    std::vector<int> m_audioTrackIndices;
    std::shared_ptr<FrameSink> m_sink;

    std::thread m_videoThread;
    std::thread m_audioThread;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_stopping{false};
    std::atomic<int> m_dropped{0};
    std::atomic<int> m_encoded{0};
    std::atomic<int> m_encoderLag{0};
    std::atomic<int> m_networkDropped{0};
    std::atomic<bool> m_paused{false};
    std::atomic<int64_t> m_pausedMs{0};
    std::atomic<int64_t> m_pausedAtMs{0};
    std::atomic<int64_t> m_lastVideoPtsUs{0};

    mutable std::mutex m_statsMutex;
    Stats m_stats;
    int64_t m_startedMs = 0;
    int64_t m_bitrateWindowMs = 0;
    qint64 m_bitrateWindowBytes = 0;
    qint64 m_totalWindowBytes = 0;
    qint64 m_audioWindowBytes = 0;
    double m_writeEmaMs = 0.0;
    double m_writeJitterMs = 0.0;
    int m_targetKbps = 0;
    int m_fps = 60;

    std::mutex m_outputMutex; // serialises muxer writes and file rotation
    QString m_outputPath;
    QString m_basePath;
    int m_part = 1;
    int m_audioTrackCount = 1;
    bool m_recordMode = true;
    bool m_remuxMp4 = false;
    QString m_lastError;
};

} // namespace nb
