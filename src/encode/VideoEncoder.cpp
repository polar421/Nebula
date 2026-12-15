// SPDX-License-Identifier: GPL-3.0-or-later
#include "encode/VideoEncoder.h"

#include "config/BitratePlanner.h"
#include "core/Core.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <chrono>
#include <cmath>

namespace nb {
namespace {

AVPixelFormat pixFmtFor(const QString &name, bool hardware)
{
    if (name == QStringLiteral("p010le")) {
        return hardware ? AV_PIX_FMT_P010LE : AV_PIX_FMT_YUV420P10LE;
    }
    if (name == QStringLiteral("yuv420p10le"))
        return AV_PIX_FMT_YUV420P10LE;
    return AV_PIX_FMT_YUV420P;
}

int swsFlagsFor(const QString &scaling)
{
    if (scaling == QStringLiteral("nearest"))
        return SWS_POINT;
    if (scaling == QStringLiteral("bicubic"))
        return SWS_BICUBIC;
    if (scaling == QStringLiteral("lanczos"))
        return SWS_LANCZOS;
    return SWS_BILINEAR;
}

AVPixelFormat frameFormat(FrameFormat f)
{
    switch (f) {
    case FrameFormat::BGRA: return AV_PIX_FMT_BGRA;
    case FrameFormat::BGRX: return AV_PIX_FMT_BGR0;
    case FrameFormat::RGBA: return AV_PIX_FMT_RGBA;
    case FrameFormat::RGBX: return AV_PIX_FMT_RGB0;
    }
    return AV_PIX_FMT_BGR0;
}

int profileFor(const EncoderPlan &plan, Codec codec)
{
    if (codec == Codec::HEVC)
        return plan.depth == PixelDepth::Ten ? AV_PROFILE_HEVC_MAIN_10 : AV_PROFILE_HEVC_MAIN;
    if (plan.depth == PixelDepth::Ten)
        return AV_PROFILE_H264_HIGH_10;
    return AV_PROFILE_H264_HIGH;
}

} // namespace

VideoEncoder::VideoEncoder() = default;

VideoEncoder::~VideoEncoder()
{
    close();
}

bool VideoEncoder::open(const VideoSettings &settingsIn, const HardwareCaps &caps, QString *error)
{
    close();
    VideoSettings settings = settingsIn;
    const bool willUseHardware = caps.hardwareAvailable(settings.codec)
                                 && settings.encoder != EncoderPreference::Software;
    const bool tenBit = caps.tenBitAvailable(settings.codec)
                        || (!willUseHardware && caps.softwareTenBitAvailable(settings.codec));
    EncoderPlan plan = BitratePlanner::plan(settings, caps.hardwareAvailable(settings.codec),
                                           tenBit);
    QString firstError;
    if (openInternal(settings, plan, &firstError)) {
        m_info.note = plan.reason;
        return true;
    }

    // Hardware failed: try the CPU encoder when the user did not force NVENC.
    if (plan.hardware && settings.encoder != EncoderPreference::Hardware) {
        logWarn(QStringLiteral("encoder"),
                QStringLiteral("hardware encoder failed (%1); falling back to CPU").arg(firstError));
        EncoderPlan sw = BitratePlanner::plan(settings, false,
                                              caps.softwareTenBitAvailable(settings.codec));
        sw.reason = QStringLiteral("NVENC unavailable, CPU encoding in use.");
        if (openInternal(settings, sw, error)) {
            m_info.note = sw.reason;
            return true;
        }
    }
    if (error)
        *error = firstError;
    return false;
}

bool VideoEncoder::openInternal(const VideoSettings &settings, const EncoderPlan &plan,
                                QString *error)
{
    const AVCodec *codec = avcodec_find_encoder_by_name(plan.encoderName.toUtf8().constData());
    if (!codec) {
        if (error)
            *error = QStringLiteral("Encoder %1 is not available in this FFmpeg build.")
                         .arg(plan.encoderName);
        return false;
    }

    m_ctx = avcodec_alloc_context3(codec);
    if (!m_ctx) {
        if (error)
            *error = QStringLiteral("Cannot allocate the encoder context.");
        return false;
    }

    const int width = settings.width & ~1;
    const int height = settings.height & ~1;
    m_ctx->width = width;
    m_ctx->height = height;
    m_ctx->time_base = AVRational{1, 1000000}; // microseconds, real time stamps
    m_ctx->framerate = AVRational{settings.fps, 1};
    m_settings = settings;
    const QString chosenFmt = settings.colorFormat.isEmpty() ? plan.pixFmt
                                                             : settings.colorFormat;
    m_ctx->pix_fmt = pixFmtFor(chosenFmt, plan.hardware);
    m_ctx->gop_size = std::max(1, settings.fps * std::max(1, settings.keyframeSeconds));
    m_ctx->max_b_frames = plan.hardware ? 2 : 3;
    m_ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    m_ctx->color_range = settings.range == ColorRange::Full ? AVCOL_RANGE_JPEG : AVCOL_RANGE_MPEG;
    m_ctx->colorspace = AVCOL_SPC_BT709;
    m_ctx->color_primaries = AVCOL_PRI_BT709;
    m_ctx->color_trc = AVCOL_TRC_BT709;
    m_ctx->profile = profileFor(plan, settings.codec);
    if (!plan.hardware)
        m_ctx->thread_count = 0;

    AVDictionary *opts = nullptr;
    // A user preset only applies to the encoder it belongs to. NVENC names
    // start with p, x264/x265 names are words.
    auto presetFor = [&settings](const QString &fallback, bool hardware) {
        const QString chosen = settings.encoderPreset.toLower();
        if (chosen.isEmpty())
            return fallback;
        if (hardware == chosen.startsWith(QLatin1Char('p')))
            return chosen;
        return fallback;
    };
    if (plan.hardware) {
        av_dict_set(&opts, "preset", presetFor(plan.accelPreset, true).toUtf8().constData(), 0);
        av_dict_set(&opts, "tune", "hq", 0);
        av_dict_set(&opts, "rc", plan.useCbr ? "cbr" : "vbr", 0);
        if (plan.bitrateKbps == 0) {
            av_dict_set_int(&opts, "cq", plan.qualityValue, 0);
            m_ctx->bit_rate = 0;
            m_ctx->rc_max_rate = int64_t(plan.maxBitrateKbps) * 1000;
            m_ctx->rc_buffer_size = int(plan.bufferSizeKbps) * 1000;
        } else {
            m_ctx->bit_rate = int64_t(plan.bitrateKbps) * 1000;
            m_ctx->rc_max_rate = int64_t(plan.maxBitrateKbps) * 1000;
            m_ctx->rc_min_rate = int64_t(plan.minBitrateKbps) * 1000;
            m_ctx->rc_buffer_size = int(plan.bufferSizeKbps) * 1000;
        }
        av_dict_set(&opts, "multipass", "qres", 0);
        av_dict_set(&opts, "spatial-aq", "1", 0);
        av_dict_set(&opts, "aq-strength", "6", 0);
        av_dict_set(&opts, "rc-lookahead", "0", 0);
    } else {
        av_dict_set(&opts, "preset", presetFor(plan.softwarePreset, false).toUtf8().constData(), 0);
        if (plan.bitrateKbps == 0) {
            av_dict_set_int(&opts, "crf", plan.qualityValue, 0);
            m_ctx->bit_rate = 0;
        } else {
            m_ctx->bit_rate = int64_t(plan.bitrateKbps) * 1000;
            m_ctx->rc_max_rate = int64_t(plan.maxBitrateKbps) * 1000;
            m_ctx->rc_buffer_size = int(plan.bufferSizeKbps) * 1000;
            if (plan.useCbr) {
                // Filler data keeps the rate close to the target even on easy
                // frames. x265 needs an explicit HRD/VBV setup; its nal-hrd
                // option is not the same as x264's.
                m_ctx->rc_min_rate = int64_t(plan.bitrateKbps) * 1000;
                if (settings.codec == Codec::HEVC) {
                    const QString params = QStringLiteral("hrd=1:vbv-bufsize=%1:vbv-maxrate=%2:filler=1")
                                               .arg(plan.bufferSizeKbps)
                                               .arg(plan.maxBitrateKbps);
                    av_dict_set(&opts, "x265-params", params.toUtf8().constData(), 0);
                } else {
                    av_dict_set(&opts, "x264-params", "nal-hrd=cbr:filler=1:force-cfr=1", 0);
                }
            }
        }
    }
    if (!settings.customOptions.isEmpty()) {
        for (const QString &part : settings.customOptions.split(QLatin1Char(';'), Qt::SkipEmptyParts)) {
            const int eq = part.indexOf(QLatin1Char('='));
            if (eq <= 0)
                continue;
            av_dict_set(&opts, part.left(eq).trimmed().toUtf8().constData(),
                        part.mid(eq + 1).trimmed().toUtf8().constData(), 0);
        }
    }

    const int rc = avcodec_open2(m_ctx, codec, &opts);
    av_dict_free(&opts);
    if (rc < 0) {
        if (error) {
            char buf[256] = {};
            av_strerror(rc, buf, sizeof(buf));
            *error = QStringLiteral("%1 could not be opened: %2")
                         .arg(plan.encoderName, QString::fromUtf8(buf));
        }
        avcodec_free_context(&m_ctx);
        return false;
    }

    m_frame = av_frame_alloc();
    if (!m_frame) {
        if (error)
            *error = QStringLiteral("Cannot allocate a video frame.");
        close();
        return false;
    }
    m_frame->format = m_ctx->pix_fmt;
    m_frame->width = width;
    m_frame->height = height;
    m_frame->color_range = m_ctx->color_range;
    m_frame->colorspace = m_ctx->colorspace;
    m_frame->color_primaries = m_ctx->color_primaries;
    m_frame->color_trc = m_ctx->color_trc;
    if (av_frame_get_buffer(m_frame, 0) < 0) {
        if (error)
            *error = QStringLiteral("Cannot allocate the conversion frame.");
        close();
        return false;
    }

    m_info.encoder = plan.encoderName;
    m_info.hardware = plan.hardware;
    m_info.pixFmt = av_get_pix_fmt_name(m_ctx->pix_fmt);
    m_info.width = width;
    m_info.height = height;
    m_info.fps = settings.fps;
    m_info.depth = plan.depth;

    logInfo(QStringLiteral("encoder"),
            QStringLiteral("opened %1 %2x%3 %4fps %5 bitrate=%6kbps cq=%7 max=%8")
                .arg(plan.encoderName)
                .arg(width)
                .arg(height)
                .arg(settings.fps)
                .arg(m_info.pixFmt)
                .arg(plan.bitrateKbps)
                .arg(plan.qualityValue)
                .arg(plan.maxBitrateKbps));
    return true;
}

bool VideoEncoder::encode(const VideoFrame &frame, int64_t ptsUs, std::vector<AVPacket *> &packets,
                          QString *error)
{
    if (!m_ctx || !m_frame) {
        if (error)
            *error = QStringLiteral("The encoder is not open.");
        return false;
    }

    const auto start = std::chrono::steady_clock::now();

    int cropX = 0, cropY = 0, cropW = frame.width, cropH = frame.height;
    if (m_settings.cropLeft > 0 || m_settings.cropRight > 0
        || m_settings.cropTop > 0 || m_settings.cropBottom > 0) {
        const int left = frame.width * std::clamp(m_settings.cropLeft, 0, 45) / 100;
        const int right = frame.width * std::clamp(m_settings.cropRight, 0, 45) / 100;
        const int top = frame.height * std::clamp(m_settings.cropTop, 0, 45) / 100;
        const int bottom = frame.height * std::clamp(m_settings.cropBottom, 0, 45) / 100;
        cropX = left & ~1;
        cropY = top & ~1;
        cropW = std::max(2, (frame.width - left - right) & ~1);
        cropH = std::max(2, (frame.height - top - bottom) & ~1);
        if (cropX + cropW > frame.width)
            cropW = std::max(2, (frame.width - cropX) & ~1);
        if (cropY + cropH > frame.height)
            cropH = std::max(2, (frame.height - cropY) & ~1);
    }
    double targetAspect = 0.0;
    if (m_settings.aspectRatio == QStringLiteral("16:9")) targetAspect = 16.0 / 9.0;
    else if (m_settings.aspectRatio == QStringLiteral("16:10")) targetAspect = 16.0 / 10.0;
    else if (m_settings.aspectRatio == QStringLiteral("4:3")) targetAspect = 4.0 / 3.0;
    else if (m_settings.aspectRatio == QStringLiteral("1:1")) targetAspect = 1.0;
    else if (m_settings.aspectRatio == QStringLiteral("21:9")) targetAspect = 21.0 / 9.0;
    if (targetAspect > 0.0) {
        const double current = double(cropW) / std::max(1, cropH);
        if (current > targetAspect) {
            const int newW = std::max(2, int(std::lround(double(cropH) * targetAspect)) & ~1);
            cropX = (cropX + std::max(0, (cropW - newW) / 2)) & ~1;
            cropW = newW;
        } else if (current < targetAspect) {
            const int newH = std::max(2, int(std::lround(double(cropW) / targetAspect)) & ~1);
            cropY = (cropY + std::max(0, (cropH - newH) / 2)) & ~1;
            cropH = newH;
        }
        if (cropX + cropW > frame.width) cropW = std::max(2, (frame.width - cropX) & ~1);
        if (cropY + cropH > frame.height) cropH = std::max(2, (frame.height - cropY) & ~1);
    }

    if (!m_sws || m_swsSrcW != frame.width || m_swsSrcH != frame.height
        || m_swsCropX != cropX || m_swsCropY != cropY
        || m_swsCropW != cropW || m_swsCropH != cropH) {
        if (m_sws)
            sws_freeContext(m_sws);
        m_sws = sws_getContext(cropW, cropH, frameFormat(frame.format), m_ctx->width,
                               m_ctx->height, m_ctx->pix_fmt,
                               swsFlagsFor(m_settings.scaling), nullptr, nullptr, nullptr);
        if (!m_sws) {
            if (error)
                *error = QStringLiteral("Cannot create the colour conversion.");
            return false;
        }
        m_swsSrcW = frame.width;
        m_swsSrcH = frame.height;
        m_swsCropX = cropX;
        m_swsCropY = cropY;
        m_swsCropW = cropW;
        m_swsCropH = cropH;
        // Source frames are full range RGB; convert to the configured range.
        const int *srcCoeffs = sws_getCoefficients(SWS_CS_ITU709);
        const int *dstCoeffs = sws_getCoefficients(SWS_CS_ITU709);
        sws_setColorspaceDetails(m_sws, srcCoeffs, 1, dstCoeffs,
                                 m_ctx->color_range == AVCOL_RANGE_JPEG ? 1 : 0, 0, 1 << 16,
                                 1 << 16);
    }

    if (av_frame_make_writable(m_frame) < 0) {
        if (error)
            *error = QStringLiteral("Cannot make the encoder frame writable.");
        return false;
    }

    const uint8_t *srcData[4] = {
        frame.pixels.data() + size_t(cropY) * size_t(frame.stride) + size_t(cropX) * 4,
        nullptr, nullptr, nullptr};
    const int srcStride[4] = {frame.stride, 0, 0, 0};
    sws_scale(m_sws, srcData, srcStride, 0, cropH, m_frame->data, m_frame->linesize);

    m_frame->pts = ptsUs;
    if (m_forceKeyframe) {
        m_frame->pict_type = AV_PICTURE_TYPE_I;
        m_forceKeyframe = false;
    } else {
        m_frame->pict_type = AV_PICTURE_TYPE_NONE;
    }

    int rc = avcodec_send_frame(m_ctx, m_frame);
    if (rc == AVERROR(EAGAIN)) {
        drain(packets);
        rc = avcodec_send_frame(m_ctx, m_frame);
    }
    if (rc < 0) {
        if (error) {
            char buf[256] = {};
            av_strerror(rc, buf, sizeof(buf));
            *error = QStringLiteral("Encoding failed: %1").arg(QString::fromUtf8(buf));
        }
        return false;
    }
    ++m_frameIndex;
    drain(packets);

    const auto end = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(end - start).count();
    m_lastMs = m_lastMs == 0.0 ? ms : m_lastMs * 0.9 + ms * 0.1;
    return true;
}

void VideoEncoder::drain(std::vector<AVPacket *> &packets)
{
    while (true) {
        AVPacket *pkt = av_packet_alloc();
        if (!pkt)
            return;
        const int rc = avcodec_receive_packet(m_ctx, pkt);
        if (rc == AVERROR(EAGAIN) || rc == AVERROR_EOF) {
            av_packet_free(&pkt);
            return;
        }
        if (rc < 0) {
            av_packet_free(&pkt);
            return;
        }
        packets.push_back(pkt);
    }
}

void VideoEncoder::flush(std::vector<AVPacket *> &packets)
{
    if (!m_ctx)
        return;
    avcodec_send_frame(m_ctx, nullptr);
    drain(packets);
}

void VideoEncoder::close()
{
    if (m_ctx) {
        avcodec_free_context(&m_ctx);
        m_ctx = nullptr;
    }
    if (m_frame) {
        av_frame_free(&m_frame);
        m_frame = nullptr;
    }
    if (m_sws) {
        sws_freeContext(m_sws);
        m_sws = nullptr;
    }
    m_swsSrcW = m_swsSrcH = 0;
    m_swsCropX = m_swsCropY = m_swsCropW = m_swsCropH = 0;
    m_info = {};
    m_frameIndex = 0;
    m_lastMs = 0.0;
}

} // namespace nb
