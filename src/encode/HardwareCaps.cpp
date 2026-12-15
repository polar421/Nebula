// SPDX-License-Identifier: GPL-3.0-or-later
#include "encode/HardwareCaps.h"

#include "core/Core.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/opt.h>
}

#include <QProcess>

namespace nb {
namespace {

// Opens an encoder with real parameters. For NVENC this creates a session, so a
// missing driver or an unsupported profile is detected here and not at record
// time.
bool probe(const char *name, int width, int height, int fps, AVPixelFormat pixFmt, int profile)
{
    const AVCodec *codec = avcodec_find_encoder_by_name(name);
    if (!codec)
        return false;
    AVCodecContext *ctx = avcodec_alloc_context3(codec);
    if (!ctx)
        return false;
    ctx->width = width;
    ctx->height = height;
    ctx->time_base = AVRational{1, fps};
    ctx->framerate = AVRational{fps, 1};
    ctx->pix_fmt = pixFmt;
    ctx->profile = profile;
    ctx->bit_rate = 8'000'000;
    ctx->gop_size = fps * 2;
    ctx->max_b_frames = 2;

    AVDictionary *opts = nullptr;
    if (QString::fromLatin1(name).contains(QStringLiteral("nvenc"))) {
        av_dict_set(&opts, "preset", "p5", 0);
        av_dict_set(&opts, "rc", "vbr", 0);
        av_dict_set_int(&opts, "cq", 23, 0);
        ctx->bit_rate = 0;
    }
    const int rc = avcodec_open2(ctx, codec, &opts);
    av_dict_free(&opts);
    avcodec_free_context(&ctx);
    return rc >= 0;
}

QString nvidiaDriver()
{
    QProcess p;
    p.start(QStringLiteral("nvidia-smi"),
            {QStringLiteral("--query-gpu=name,driver_version"),
             QStringLiteral("--format=csv,noheader")});
    if (!p.waitForFinished(1500))
        return {};
    const QString out = QString::fromUtf8(p.readAllStandardOutput()).trimmed();
    return out;
}

} // namespace

HardwareCaps HardwareCaps::detect()
{
    HardwareCaps c;
    c.nvencH264 = probe("h264_nvenc", 1920, 1080, 60, AV_PIX_FMT_YUV420P, AV_PROFILE_H264_HIGH);
    c.nvencHevc = probe("hevc_nvenc", 1920, 1080, 60, AV_PIX_FMT_YUV420P, AV_PROFILE_HEVC_MAIN);
    c.nvencHevc10 = c.nvencHevc
                    && probe("hevc_nvenc", 1920, 1080, 60, AV_PIX_FMT_P010LE,
                             AV_PROFILE_HEVC_MAIN_10);
    // 4K 120 is a real encoder configuration, not a guess from the GPU name.
    c.nvencHevc4k120 = c.nvencHevc
                       && probe("hevc_nvenc", 3840, 2160, 120, AV_PIX_FMT_YUV420P,
                                AV_PROFILE_HEVC_MAIN);
    // Software encoders only matter as a fallback; their presence is cheap to check.
    c.x264 = avcodec_find_encoder_by_name("libx264") != nullptr;
    c.x265 = avcodec_find_encoder_by_name("libx265") != nullptr;
    c.x265TenBit = c.x265
                   && probe("libx265", 1920, 1080, 60, AV_PIX_FMT_YUV420P10LE,
                            AV_PROFILE_HEVC_MAIN_10);

    // Only look for VA-API when NVENC gave nothing; opening VA-API without a
    // hardware frames context is noisy and pointless on an NVIDIA system.
    if (!c.nvencH264 && !c.nvencHevc) {
        c.vaapiH264 = probe("h264_vaapi", 1920, 1080, 60, AV_PIX_FMT_VAAPI, AV_PROFILE_H264_HIGH);
        c.vaapiHevc = probe("hevc_vaapi", 1920, 1080, 60, AV_PIX_FMT_VAAPI, AV_PROFILE_HEVC_MAIN);
    }

    const QString gpu = nvidiaDriver();
    if (!gpu.isEmpty()) {
        const QStringList parts = gpu.split(QLatin1Char(','));
        c.gpuName = parts.value(0).trimmed();
        c.driverVersion = parts.value(1).trimmed();
    }
    if (!c.nvencH264 && !c.nvencHevc) {
        c.note = QStringLiteral("No NVENC session available. CPU encoding will be used. "
                                "Check the NVIDIA driver and the nvidia_uvm module.");
    } else if (!c.nvencHevc10) {
        c.note = QStringLiteral("NVENC is available but 10-bit HEVC could not be opened.");
    }
    c.note = c.note.isEmpty()
                 ? QStringLiteral("NVENC ready: H.264 and HEVC, 10-bit HEVC supported.")
                 : c.note;
    logInfo(QStringLiteral("caps"),
            QStringLiteral("h264_nvenc=%1 hevc_nvenc=%2 hevc10=%3 hevc4k120=%4 x264=%5 x265=%6 x265_10bit=%7 gpu=%8")
                .arg(c.nvencH264)
                .arg(c.nvencHevc)
                .arg(c.nvencHevc10)
                .arg(c.nvencHevc4k120)
                .arg(c.x264)
                .arg(c.x265)
                .arg(c.x265TenBit)
                .arg(c.gpuName));
    return c;
}

const HardwareCaps &HardwareCaps::cached()
{
    static HardwareCaps caps = detect();
    return caps;
}

QString HardwareCaps::summary() const
{
    QStringList parts;
    if (nvencH264)
        parts << QStringLiteral("NVENC H.264");
    if (nvencHevc)
        parts << QStringLiteral("NVENC HEVC");
    if (nvencHevc10)
        parts << QStringLiteral("NVENC HEVC 10-bit");
    if (nvencHevc4k120)
        parts << QStringLiteral("NVENC HEVC 4K120");
    if (vaapiH264)
        parts << QStringLiteral("VA-API H.264 detected (probe only, not usable)");
    if (vaapiHevc)
        parts << QStringLiteral("VA-API HEVC detected (probe only, not usable)");
    if (x264)
        parts << QStringLiteral("x264");
    if (x265)
        parts << QStringLiteral("x265");
    return parts.isEmpty() ? QStringLiteral("No encoder found") : parts.join(QStringLiteral(", "));
}

} // namespace nb
