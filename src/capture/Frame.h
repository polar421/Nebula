// SPDX-License-Identifier: GPL-3.0-or-later
// Capture primitives: an immutable video frame, a frame sink used to fan a
// single capture pipeline out to several encoders, and format helpers.
#pragma once

#include <QImage>
#include <QMutex>
#include <QSize>
#include <QString>
#include <QWaitCondition>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace nb {

enum class FrameFormat { BGRA, BGRX, RGBA, RGBX };

inline int bytesPerPixel(FrameFormat f)
{
    Q_UNUSED(f);
    return 4;
}

struct VideoFrame {
    int width = 0;
    int height = 0;
    int stride = 0;
    FrameFormat format = FrameFormat::BGRX;
    std::vector<uint8_t> pixels; // stride * height bytes, no padding rows
    int64_t ptsNs = 0;
    uint64_t sequence = 0;
    QString source;

    int64_t byteSize() const { return qint64(stride) * height; }
};

using FramePtr = std::shared_ptr<const VideoFrame>;

inline QImage frameToImage(const VideoFrame &f, int maxWidth = 0)
{
    if (f.width <= 0 || f.height <= 0 || f.pixels.empty())
        return {};
    const QImage::Format fmt = (f.format == FrameFormat::RGBA || f.format == FrameFormat::RGBX)
                                   ? QImage::Format_RGBA8888
                                   : QImage::Format_RGB32;
    QImage img(f.pixels.data(), f.width, f.height, f.stride, fmt);
    QImage copy = img.copy();
    if (maxWidth > 0 && copy.width() > maxWidth)
        copy = copy.scaledToWidth(maxWidth, Qt::FastTransformation);
    return copy;
}

// One producer, many consumers. Consumers that fall behind keep only the newest
// frame; the older one is counted as dropped.
class FrameSink {
public:
    explicit FrameSink(QString id = {}) : m_id(std::move(id)) {}

    QString id() const { return m_id; }

    void push(const FramePtr &frame)
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (m_pending)
                ++m_dropped;
            m_pending = frame;
            ++m_received;
            m_wake = true;
        }
        m_cv.notify_all();
    }

    // Blocks until a new frame arrives or the timeout expires.
    bool wait(int timeoutMs)
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        if (!m_cv.wait_for(lock, std::chrono::milliseconds(timeoutMs), [this] { return m_wake || m_stop; }))
            return false;
        return m_wake && !m_stop;
    }

    FramePtr take()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_wake = false;
        return std::move(m_pending);
    }

    FramePtr peek() const
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_pending;
    }

    void wake()
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_stop = true;
        }
        m_cv.notify_all();
    }

    uint64_t received() const { return m_received.load(); }
    uint64_t dropped() const { return m_dropped.load(); }

    void reset()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_pending.reset();
        m_wake = false;
        m_stop = false;
        m_received = 0;
        m_dropped = 0;
    }

private:
    QString m_id;
    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    FramePtr m_pending;
    bool m_wake = false;
    bool m_stop = false;
    std::atomic<uint64_t> m_received{0};
    std::atomic<uint64_t> m_dropped{0};
};

} // namespace nb
