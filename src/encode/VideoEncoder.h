// SPDX-License-Identifier: GPL-3.0-or-later
// FFmpeg based video encoder: NVENC when available, x264/x265 otherwise.
#pragma once

#include "capture/Frame.h"
#include "config/BitratePlanner.h"
#include "config/Config.h"
#include "encode/HardwareCaps.h"

#include <QString>

#include <vector>

struct AVCodecContext;
struct AVPacket;
struct AVFrame;
struct SwsContext;

namespace nb {

struct VideoEncoderInfo {
    QString encoder;
    QString pixFmt;
    QString note;
    bool hardware = false;
    int width = 0;
    int height = 0;
    int fps = 60;
    PixelDepth depth;
};

class VideoEncoder {
public:
    VideoEncoder();
    ~VideoEncoder();

    // Opens the encoder using the bitrate plan. Falls back to software when the
    // hardware session cannot be created and the preference allows it.
    bool open(const VideoSettings &settings, const HardwareCaps &caps, QString *error);

    // Encodes one captured frame. ptsUs is the presentation time in microseconds.
    bool encode(const VideoFrame &frame, int64_t ptsUs, std::vector<AVPacket *> &packets,
                QString *error);
    void flush(std::vector<AVPacket *> &packets);
    void close();

    void requestKeyframe() { m_forceKeyframe = true; }

    AVCodecContext *context() const { return m_ctx; }
    const VideoEncoderInfo &info() const { return m_info; }
    bool isValid() const { return m_ctx != nullptr; }
    double lastFrameMs() const { return m_lastMs; }

private:
    bool openInternal(const VideoSettings &settings, const EncoderPlan &plan, QString *error);
    void drain(std::vector<AVPacket *> &packets);

    AVCodecContext *m_ctx = nullptr;
    AVFrame *m_frame = nullptr;
    SwsContext *m_sws = nullptr;
    int m_swsSrcW = 0;
    int m_swsSrcH = 0;
    int m_swsCropX = 0;
    int m_swsCropY = 0;
    int m_swsCropW = 0;
    int m_swsCropH = 0;
    VideoSettings m_settings; // scaling choice is needed per frame conversion
    VideoEncoderInfo m_info;
    int64_t m_frameIndex = 0;
    bool m_forceKeyframe = false;
    double m_lastMs = 0.0;
    QString m_devicePath;
};

} // namespace nb
