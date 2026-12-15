// SPDX-License-Identifier: GPL-3.0-or-later
// One capture pipeline, many consumers. Recording and streaming share the same
// screen capture; each encoder gets its own sink and scales from the captured
// frame, so no duplicate capture pipeline is created.
#pragma once

#include "capture/Frame.h"
#include "capture/PipeWireVideo.h"
#include "capture/PortalScreencast.h"
#include "config/Config.h"

#include <QImage>
#include <QObject>
#include <QSize>

#include <atomic>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace nb {

class CaptureEngine : public QObject {
    Q_OBJECT
public:
    enum class State { Idle, Waiting, Running };

    explicit CaptureEngine(QObject *parent = nullptr);
    ~CaptureEngine() override;

    // May return false for immediate problems, or true while the portal picker
    // is open (state Waiting). Emits started() or failed() in both cases.
    bool start(const SourceSettings &source, int width, int height, int fps, bool cursor = true);
    void stop();
    bool restart(int width, int height, int fps, bool cursor = true);

    State state() const { return m_state; }
    bool running() const { return m_state == State::Running; }
    bool busy() const { return m_state != State::Idle; }
    QString error() const { return m_error; }
    QString info() const { return m_info; }
    QString restoreToken() const { return m_restoreToken; }
    QSize capturedSize() const;
    double capturedFps() const { return m_measuredFps.load(); }
    quint64 framesCaptured() const { return m_framesCaptured.load(); }
    double captureLatencyMs() const { return m_latencyEmaMs.load(); }

    std::shared_ptr<FrameSink> addSink(const QString &id);
    void removeSink(const std::shared_ptr<FrameSink> &sink);
    void clearSinks();

    // Latest frame, used by the preview image provider.
    FramePtr latestFrame() const;
    quint64 previewVersion() const { return m_previewVersion.load(); }
    QImage previewImage(int maxWidth = 960) const;

    // Test pattern needs no permissions and is used by --self-test and demos.
    static bool testPatternAvailable() { return true; }
    // Desktop, window and VR mirror capture follow the capture cursor toggle.
    static bool portalCursorEnabled(const SourceSettings &source, bool cursor)
    {
        Q_UNUSED(source);
        return cursor;
    }

signals:
    void started();
    void failed(const QString &message);
    void stopped();
    void frameAvailable();
    void sourceSelected(const QString &restoreToken);

private:
    void setState(State s);
    void publish(const FramePtr &frame);
    void failWith(const QString &message);
    void startTestPattern(int width, int height, int fps);
    void stopTestPattern();
    void startPipeWire(uint32_t nodeId, quint64 serial, int fd, int fps);
    void startPortal(const SourceSettings &source, int fps);

    State m_state = State::Idle;
    QString m_error;
    QString m_info;
    SourceSettings m_source;
    QString m_restoreToken;
    int m_width = 1920;
    int m_height = 1080;
    int m_fps = 60;
    bool m_cursor = true;

    PortalScreencast *m_portal = nullptr;
    std::unique_ptr<PipeWireVideo> m_pipewire;
    std::vector<std::shared_ptr<FrameSink>> m_sinks;
    mutable std::mutex m_frameMutex;
    FramePtr m_lastFrame;
    std::atomic<quint64> m_previewVersion{0};

    std::thread m_testThread;
    std::atomic<bool> m_testStop{false};

    // fps measurement
    mutable std::mutex m_statMutex;
    int64_t m_statWindowStartNs = 0;
    int m_statFrames = 0;
    std::atomic<double> m_measuredFps{0.0};
    std::atomic<quint64> m_framesCaptured{0};
    std::atomic<double> m_latencyEmaMs{0.0};
    int64_t m_lastFrameReadyEmitNs = 0;
};

} // namespace nb
