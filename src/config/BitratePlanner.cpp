// SPDX-License-Identifier: GPL-3.0-or-later
#include "config/BitratePlanner.h"

#include <algorithm>
#include <cmath>

namespace nb {
namespace {

double presetBpp(QualityPreset p)
{
    switch (p) {
    case QualityPreset::SmallFiles: return 0.042;
    case QualityPreset::Balanced: return 0.085;
    case QualityPreset::HighQuality: return 0.150;
    case QualityPreset::Maximum: return 0.240;
    }
    return 0.085;
}

int nearestAudioKbps(int kbps)
{
    return std::clamp(kbps, 64, 320);
}

} // namespace

double BitratePlanner::bitsPerPixel(QualityPreset preset, Codec codec, bool tenBit)
{
    double bpp = presetBpp(preset);
    if (codec == Codec::HEVC)
        bpp *= 0.70; // HEVC reaches the same quality with fewer bits
    if (tenBit)
        bpp *= 1.08; // 10 bit helps banding but costs a little more
    return std::max(0.012, bpp);
}

int BitratePlanner::autoBitrateKbps(const VideoSettings &video)
{
    const double pixels = double(video.width) * double(video.height);
    const double bpp = bitsPerPixel(video.quality, video.codec, video.tenBit);
    double kbps = pixels * double(std::max(1, video.fps)) * bpp / 1000.0;
    // Small resolutions look fine with slightly fewer bits, big ones need a
    // little more to keep details (encoder overhead is not linear).
    const double scale = double(video.width) / 1920.0;
    if (scale > 1.0)
        kbps *= 1.0 + (scale - 1.0) * 0.12;
    return std::clamp(int(std::lround(kbps)), 800, 200000);
}

EncoderPlan BitratePlanner::plan(const VideoSettings &video, bool hardwareAvailable,
                                bool tenBitSupported)
{
    EncoderPlan p;
    const bool wantTenBit = video.tenBit && video.codec == Codec::HEVC;
    p.depth = (wantTenBit && tenBitSupported) ? PixelDepth::Ten : PixelDepth::Eight;
    if (wantTenBit && !tenBitSupported)
        p.reason = QStringLiteral("10-bit is not available for this encoder; using 8-bit.");

    const bool useHardware = hardwareAvailable && video.encoder != EncoderPreference::Software;
    p.hardware = useHardware;
    if (video.encoder == EncoderPreference::Hardware && !hardwareAvailable)
        p.reason = QStringLiteral("Hardware encoder not available; falling back to CPU encoding.");

    if (useHardware) {
        p.encoderName = video.codec == Codec::HEVC ? QStringLiteral("hevc_nvenc")
                                                   : QStringLiteral("h264_nvenc");
    } else {
        p.encoderName = video.codec == Codec::HEVC ? QStringLiteral("libx265")
                                                   : QStringLiteral("libx264");
    }
    p.pixFmt = p.depth == PixelDepth::Ten ? QStringLiteral("p010le") : QStringLiteral("yuv420p");
    p.range = video.range;
    p.profile = video.codec == Codec::HEVC
                    ? (p.depth == PixelDepth::Ten ? QStringLiteral("main10") : QStringLiteral("main"))
                    : QStringLiteral("high");
    p.gopFrames = std::max(1, video.fps * std::max(1, video.keyframeSeconds));
    p.qualityValue = qualityValue(video.quality, video.codec, video.mode);
    p.accelPreset = accelPreset(video.quality);
    p.softwarePreset = softwarePreset(video.quality);

    switch (video.mode) {
    case BitrateMode::Quality:
        // Constant quality with a generous ceiling: small files unless the
        // content really needs the bits.
        p.bitrateKbps = 0;
        p.maxBitrateKbps = std::max(autoBitrateKbps(video) * 3, video.maxBitrateKbps);
        p.bufferSizeKbps = std::max(p.maxBitrateKbps, 2000);
        p.reason = QStringLiteral("Automatic quality (constant quality, %1)").arg(qualityName(video.quality));
        break;
    case BitrateMode::Auto:
        p.bitrateKbps = autoBitrateKbps(video);
        p.maxBitrateKbps = p.bitrateKbps * 3 / 2;
        p.bufferSizeKbps = std::max(p.bitrateKbps, 1000);
        p.reason = QStringLiteral("Automatic bitrate from %1 preset").arg(qualityName(video.quality));
        break;
    case BitrateMode::Cbr:
        // A fixed budget. The encoder must not exceed it, so min = max = target.
        p.bitrateKbps = std::clamp(video.bitrateKbps, 500, 200000);
        p.minBitrateKbps = p.bitrateKbps;
        p.maxBitrateKbps = p.bitrateKbps;
        p.bufferSizeKbps = std::max(p.bitrateKbps, 1000);
        p.useCbr = true;
        p.reason = QStringLiteral("Constant bitrate %1 kbit/s").arg(p.bitrateKbps);
        break;
    case BitrateMode::Manual:
    case BitrateMode::Vbr: {
        VideoSettings v = video;
        v.mode = BitrateMode::Vbr;
        normalizeManual(v);
        p.bitrateKbps = v.bitrateKbps;
        p.minBitrateKbps = v.minBitrateKbps > 0 ? v.minBitrateKbps : v.bitrateKbps * 6 / 10;
        p.maxBitrateKbps = v.maxBitrateKbps > 0 ? v.maxBitrateKbps : v.bitrateKbps * 3 / 2;
        p.bufferSizeKbps = std::max(p.bitrateKbps, 1000);
        p.useCbr = false;
        p.reason = QStringLiteral("Variable bitrate: target %1 kbit/s, maximum %2 kbit/s")
                       .arg(p.bitrateKbps)
                       .arg(p.maxBitrateKbps);
        break;
    }
    }

    if (p.bitrateKbps == 0 && p.maxBitrateKbps == 0)
        p.maxBitrateKbps = autoBitrateKbps(video);
    return p;
}

SizeEstimate BitratePlanner::estimate(const VideoSettings &video, int audioKbpsPerTrack,
                                      int audioTracks)
{
    SizeEstimate e;
    e.qualityMode = video.mode == BitrateMode::Quality;
    if (video.mode == BitrateMode::Manual || video.mode == BitrateMode::Cbr
        || video.mode == BitrateMode::Vbr)
        e.videoKbps = std::clamp(video.bitrateKbps, 100, 200000);
    else
        e.videoKbps = autoBitrateKbps(video); // quality and auto estimate
    e.audioKbps = nearestAudioKbps(audioKbpsPerTrack) * std::clamp(audioTracks, 0, 4);
    e.videoBytesPerHour = qint64(double(e.videoKbps) * 1000.0 / 8.0 * 3600.0);
    e.audioBytesPerHour = qint64(double(e.audioKbps) * 1000.0 / 8.0 * 3600.0);
    e.bytesPerHour = e.videoBytesPerHour + e.audioBytesPerHour;
    return e;
}

qint64 BitratePlanner::bytesForDuration(const VideoSettings &video, int audioKbpsPerTrack,
                                        int audioTracks, double seconds)
{
    if (seconds <= 0.0)
        return 0;
    const SizeEstimate hourly = estimate(video, audioKbpsPerTrack, audioTracks);
    return qint64(double(hourly.bytesPerHour) * seconds / 3600.0);
}

qint64 BitratePlanner::secondsUntilSizeCap(const VideoSettings &video, qint64 capBytes)
{
    if (capBytes <= 0 || video.maxFileSizeMb <= 0)
        return 0;
    const SizeEstimate e = estimate(video, 192, std::max(1, video.fps > 0 ? 1 : 1));
    const double bytesPerSecond = double(e.videoKbps) * 1000.0 / 8.0;
    if (bytesPerSecond <= 1.0)
        return 0;
    return qint64(double(capBytes) / bytesPerSecond);
}

void BitratePlanner::normalizeManual(VideoSettings &video)
{
    video.bitrateKbps = std::clamp(video.bitrateKbps, 500, 200000);
    if (video.minBitrateKbps > 0 && video.minBitrateKbps > video.bitrateKbps)
        video.bitrateKbps = video.minBitrateKbps;
    if (video.maxBitrateKbps > 0 && video.maxBitrateKbps < video.bitrateKbps)
        video.bitrateKbps = video.maxBitrateKbps;
    if (video.minBitrateKbps > 0 && video.maxBitrateKbps > 0
        && video.minBitrateKbps > video.maxBitrateKbps) {
        std::swap(video.minBitrateKbps, video.maxBitrateKbps);
    }
}

int BitratePlanner::clampBitrate(int kbps, const VideoSettings &video)
{
    int lo = 500;
    int hi = 200000;
    if (video.minBitrateKbps > 0)
        lo = video.minBitrateKbps;
    if (video.maxBitrateKbps > 0)
        hi = video.maxBitrateKbps;
    if (lo > hi)
        std::swap(lo, hi);
    return std::clamp(kbps, lo, hi);
}

int BitratePlanner::qualityValue(QualityPreset preset, Codec codec, BitrateMode mode)
{
    // Lower is better quality. CQ for NVENC, CRF for x264/x265.
    int base = 23;
    switch (preset) {
    case QualityPreset::SmallFiles: base = 28; break;
    case QualityPreset::Balanced: base = 23; break;
    case QualityPreset::HighQuality: base = 19; break;
    case QualityPreset::Maximum: base = 15; break;
    }
    if (codec == Codec::HEVC)
        base += 2; // HEVC scale maps a little differently
    if (mode == BitrateMode::Auto)
        base += 2;
    return base;
}

QString BitratePlanner::accelPreset(QualityPreset preset)
{
    switch (preset) {
    case QualityPreset::SmallFiles: return QStringLiteral("p4");
    case QualityPreset::Balanced: return QStringLiteral("p5");
    case QualityPreset::HighQuality: return QStringLiteral("p6");
    case QualityPreset::Maximum: return QStringLiteral("p7");
    }
    return QStringLiteral("p5");
}

QString BitratePlanner::softwarePreset(QualityPreset preset)
{
    switch (preset) {
    case QualityPreset::SmallFiles: return QStringLiteral("veryfast");
    case QualityPreset::Balanced: return QStringLiteral("faster");
    case QualityPreset::HighQuality: return QStringLiteral("medium");
    case QualityPreset::Maximum: return QStringLiteral("slow");
    }
    return QStringLiteral("faster");
}

int BitratePlanner::maxWidth(Codec codec, bool tenBit)
{
    Q_UNUSED(tenBit);
    // Ampere consumer NVENC: 4096 wide for H.264, 8192 for HEVC. Software
    // encoders go higher; the encoder probe reports the real limit.
    return codec == Codec::H264 ? 4096 : 8192;
}

int BitratePlanner::maxHeight(Codec codec, bool tenBit)
{
    Q_UNUSED(tenBit);
    return codec == Codec::H264 ? 4096 : 8192;
}

} // namespace nb
