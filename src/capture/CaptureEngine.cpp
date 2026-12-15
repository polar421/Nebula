// SPDX-License-Identifier: GPL-3.0-or-later
#include "capture/CaptureEngine.h"

#include "core/Core.h"

#include <QMetaObject>
#include <QTimer>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <unistd.h>

namespace nb {
namespace {

int64_t nowNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// Build a recognisable frame: colour bars, a moving block and a frame counter
// drawn as a bar. Enough to verify encoding and to demo without permissions.
FramePtr makeTestFrame(int width, int height, uint64_t index)
{
    auto f = std::make_shared<VideoFrame>();
    f->width = width;
    f->height = height;
    f->stride = width * 4;
    f->format = FrameFormat::BGRX;
    f->pixels.resize(size_t(f->stride) * size_t(height));
    uint8_t *base = f->pixels.data();

    static const uint8_t bars[8][3] = {{235, 235, 235}, {235, 235, 16}, {16, 235, 235},
                                       {16, 235, 16},   {235, 16, 235}, {235, 16, 16},
                                       {16, 16, 235},   {16, 16, 16}};
    const int barW = std::max(1, width / 8);
    const int top = height * 3 / 4;
    for (int y = 0; y < height; ++y) {
        uint8_t *row = base + size_t(y) * size_t(f->stride);
        if (y < top) {
            // dark gradient background
            const uint8_t v = uint8_t(14 + (y * 24) / std::max(1, top));
            for (int x = 0; x < width; ++x) {
                row[x * 4 + 0] = uint8_t(std::min(255, v + (x * 12) / std::max(1, width)));
                row[x * 4 + 1] = v;
                row[x * 4 + 2] = uint8_t(std::min(255, v + 30));
                row[x * 4 + 3] = 255;
            }
        } else {
            for (int x = 0; x < width; ++x) {
                const int b = std::min(7, x / barW);
                row[x * 4 + 0] = bars[b][0];
                row[x * 4 + 1] = bars[b][1];
                row[x * 4 + 2] = bars[b][2];
                row[x * 4 + 3] = 255;
            }
        }
    }

    // moving block (easy to spot dropped frames)
    const int size = std::max(24, height / 8);
    const int spanX = std::max(1, width - size);
    const int bx = int((index * 11) % uint64_t(spanX));
    const int by = std::max(0, (height / 3) - size / 2);
    for (int y = 0; y < size && by + y < height; ++y) {
        uint8_t *row = base + size_t(by + y) * size_t(f->stride);
        for (int x = 0; x < size; ++x) {
            row[(bx + x) * 4 + 0] = 90;
            row[(bx + x) * 4 + 1] = 220;
            row[(bx + x) * 4 + 2] = 255;
        }
    }

    // frame counter as a growing bar
    const int barHeight = std::max(4, height / 90);
    const int progress = int(index % 300) * std::max(1, width) / 300;
    for (int y = height - barHeight; y < height; ++y) {
        uint8_t *row = base + size_t(y) * size_t(f->stride);
        for (int x = 0; x < progress; ++x) {
            row[x * 4 + 0] = 255;
            row[x * 4 + 1] = 120;
            row[x * 4 + 2] = 60;
        }
    }

    f->ptsNs = nowNs();
    f->sequence = index;
    f->source = QStringLiteral("test-pattern");
    return f;
}

} // namespace

CaptureEngine::CaptureEngine(QObject *parent)
    : QObject(parent)
{
    m_portal = new PortalScreencast(this);
    connect(m_portal, &PortalScreencast::ready, this,
            [this](const QList<PortalScreencast::Stream> &streams, int fd, const QString &restore) {
                if (streams.isEmpty()) {
                    failWith(QStringLiteral("No capture stream was returned."));
                    return;
                }
                if (!restore.isEmpty()) {
                    // The caller persists the token through the settings object.
                    m_source.restoreToken = restore;
                    m_restoreToken = restore;
                }
                const PortalScreencast::Stream stream = streams.first();
                logInfo(QStringLiteral("capture"),
                        QStringLiteral("portal stream node %1, serial %2")
                            .arg(stream.nodeId)
                            .arg(stream.pipewireSerial));
                startPipeWire(stream.nodeId, stream.pipewireSerial, fd, m_fps);
            });
    connect(m_portal, &PortalScreencast::failed, this, [this](const QString &msg) {
        if (m_state == State::Waiting)
            failWith(msg);
    });
}

CaptureEngine::~CaptureEngine()
{
    stop();
}

bool CaptureEngine::start(const SourceSettings &source, int width, int height, int fps,
                          bool cursor)
{
    if (m_state != State::Idle) {
        m_error = QStringLiteral("Capture is already running.");
        return false;
    }
    m_error.clear();
    m_source = source;
    m_restoreToken.clear();
    m_width = std::max(2, width) & ~1;
    m_height = std::max(2, height) & ~1;
    m_fps = std::clamp(fps, 1, 240);
    m_cursor = cursor;
    m_statFrames = 0;
    m_statWindowStartNs = nowNs();
    m_measuredFps = 0.0;
    m_framesCaptured = 0;
    m_latencyEmaMs = 0.0;

    if (source.kind == CaptureKind::TestPattern) {
        setState(State::Waiting);
        startTestPattern(m_width, m_height, m_fps);
        return true;
    }
    if (source.kind == CaptureKind::PipeWireNode) {
        bool ok = false;
        uint node = source.pipewireNode.toUInt(&ok);
        if (!ok || node == 0) {
            failWith(QStringLiteral("The custom capture source is not a valid PipeWire node id."));
            return false;
        }
        setState(State::Waiting);
        startPipeWire(node, 0, -1, m_fps);
        return true;
    }
    startPortal(source, m_fps);
    return m_state != State::Idle;
}

void CaptureEngine::startPortal(const SourceSettings &source, int fps)
{
    const bool wantsWindow = source.kind == CaptureKind::Window
                             || source.kind == CaptureKind::VrMirror;
    const uint types = wantsWindow ? 2u : 1u;
    setState(State::Waiting);
    m_info = QStringLiteral("Waiting for the screen sharing permission...");
    // VR mirror capture never includes the pointer; desktop/window follows the
    // recording cursor toggle. PipeWire node capture uses that node's own setting.
    m_portal->start(types, portalCursorEnabled(source, m_cursor), source.restoreToken);
    Q_UNUSED(fps);
}

void CaptureEngine::startPipeWire(uint32_t nodeId, quint64 serial, int fd, int fps)
{
    m_pipewire = std::make_unique<PipeWireVideo>();
    QString err;
    const bool ok = m_pipewire->start(
        nodeId, serial, fd, fps,
        [this](const FramePtr &f) { publish(f); },
        [this](const QString &message) {
            QMetaObject::invokeMethod(this, [this, message]() { failWith(message); },
                                      Qt::QueuedConnection);
        },
        [this](const QString &description) {
            QMetaObject::invokeMethod(this, [this, description]() { m_info = description; },
                                      Qt::QueuedConnection);
        },
        &err);
    if (fd >= 0)
        ::close(fd);
    if (!ok) {
        failWith(err);
        return;
    }
    setState(State::Running);
    const QSize sz = m_pipewire->negotiatedSize();
    m_info = m_pipewire->negotiatedDescription().isEmpty()
                 ? QStringLiteral("Capturing a PipeWire video stream")
                 : m_pipewire->negotiatedDescription();
    if (sz.isValid())
        m_info += QStringLiteral(" (%1x%2)").arg(sz.width()).arg(sz.height());
    if (!m_restoreToken.isEmpty())
        emit sourceSelected(m_restoreToken);
    emit started();
}

void CaptureEngine::startTestPattern(int width, int height, int fps)
{
    m_testStop = false;
    const int interval = std::max(1, 1000000 / std::max(1, fps));
    m_testThread = std::thread([this, width, height, fps, interval]() {
        const auto start = std::chrono::steady_clock::now();
        uint64_t i = 0;
        while (!m_testStop.load()) {
            const auto target = start + std::chrono::microseconds(int64_t(i) * interval);
            std::this_thread::sleep_until(target);
            if (m_testStop.load())
                break;
            publish(makeTestFrame(width, height, i));
            if (i == 0) {
                QMetaObject::invokeMethod(this, [this, width, height, fps]() {
                    m_info = QStringLiteral("Test pattern %1x%2 @ %3 FPS")
                                 .arg(width)
                                 .arg(height)
                                 .arg(fps);
                    setState(State::Running);
                    emit started();
                }, Qt::QueuedConnection);
            }
            ++i;
        }
    });
}

void CaptureEngine::stopTestPattern()
{
    m_testStop = true;
    if (m_testThread.joinable())
        m_testThread.join();
}

void CaptureEngine::stop()
{
    if (m_state == State::Idle && !m_pipewire)
        return;
    stopTestPattern();
    if (m_pipewire) {
        m_pipewire->stop();
        m_pipewire.reset();
    }
    if (m_portal)
        m_portal->cancel();
    for (auto &sink : m_sinks)
        sink->wake();
    setState(State::Idle);
    m_info.clear();
    logInfo(QStringLiteral("capture"), QStringLiteral("capture stopped"));
    emit stopped();
}

bool CaptureEngine::restart(int width, int height, int fps, bool cursor)
{
    const SourceSettings src = m_source;
    stop();
    return start(src, width, height, fps, cursor);
}

QSize CaptureEngine::capturedSize() const
{
    std::lock_guard<std::mutex> lock(m_frameMutex);
    if (m_lastFrame)
        return QSize(m_lastFrame->width, m_lastFrame->height);
    return {};
}

std::shared_ptr<FrameSink> CaptureEngine::addSink(const QString &id)
{
    auto sink = std::make_shared<FrameSink>(id);
    m_sinks.push_back(sink);
    return sink;
}

void CaptureEngine::removeSink(const std::shared_ptr<FrameSink> &sink)
{
    m_sinks.erase(std::remove(m_sinks.begin(), m_sinks.end(), sink), m_sinks.end());
}

void CaptureEngine::clearSinks()
{
    m_sinks.clear();
}

void CaptureEngine::publish(const FramePtr &frame)
{
    if (!frame)
        return;
    {
        std::lock_guard<std::mutex> lock(m_frameMutex);
        m_lastFrame = frame;
        m_previewVersion.fetch_add(1);
    }
    for (auto &sink : m_sinks)
        sink->push(frame);

    const int64_t ns = nowNs();
    ++m_framesCaptured;
    if (frame->ptsNs > 0 && frame->source.startsWith(QStringLiteral("pipewire"))) {
        const double latencyMs = std::max(0.0, double(ns - frame->ptsNs) / 1'000'000.0);
        const double previous = m_latencyEmaMs.load();
        m_latencyEmaMs.store(previous <= 0.0 ? latencyMs : previous * 0.9 + latencyMs * 0.1);
    }
    {
        std::lock_guard<std::mutex> lock(m_statMutex);
        ++m_statFrames;
        if (m_statWindowStartNs == 0)
            m_statWindowStartNs = ns;
        else if (ns - m_statWindowStartNs >= 1'000'000'000LL) {
            const double seconds = double(ns - m_statWindowStartNs) / 1e9;
            m_measuredFps = double(m_statFrames) / std::max(0.001, seconds);
            m_statFrames = 0;
            m_statWindowStartNs = ns;
        }
    }

    // Preview repaint at most ~20 times per second.
    if (ns - m_lastFrameReadyEmitNs > 50'000'000LL) {
        m_lastFrameReadyEmitNs = ns;
        emit frameAvailable();
    }
}

FramePtr CaptureEngine::latestFrame() const
{
    std::lock_guard<std::mutex> lock(m_frameMutex);
    return m_lastFrame;
}

QImage CaptureEngine::previewImage(int maxWidth) const
{
    FramePtr f = latestFrame();
    if (!f)
        return {};
    return frameToImage(*f, maxWidth);
}

void CaptureEngine::failWith(const QString &message)
{
    logError(QStringLiteral("capture"), message);
    m_error = message;
    stopTestPattern();
    if (m_pipewire) {
        m_pipewire->stop();
        m_pipewire.reset();
    }
    if (m_portal)
        m_portal->cancel();
    setState(State::Idle);
    emit failed(message);
}

void CaptureEngine::setState(State s)
{
    m_state = s;
}

} // namespace nb
