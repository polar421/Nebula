// SPDX-License-Identifier: GPL-3.0-or-later
// Nebula - pure bitrate / quality planning logic. No FFmpeg, no Qt GUI, so it
// is cheap to unit test and reuse from the encoder layer.
#pragma once

#include "config/Config.h"

#include <QString>

namespace nb {

enum class PixelDepth { Eight = 8, Ten = 10 };

struct EncoderPlan {
    QString encoderName;        // "h264_nvenc", "hevc_nvenc", "libx264", "libx265"
    bool hardware = false;
    PixelDepth depth = PixelDepth::Eight;
    int bitrateKbps = 0;        // target; 0 means "quality controlled"
    int minBitrateKbps = 0;
    int maxBitrateKbps = 0;
    int bufferSizeKbps = 0;
    int qualityValue = 0;       // NVENC CQ / x264 CRF
    QString accelPreset;        // NVENC p1..p7
    QString softwarePreset;     // x264/x265 preset
    QString tune;
    int gopFrames = 0;
    bool useCbr = false;        // streaming: constant bitrate
    QString profile;
    ColorRange range = ColorRange::Limited;
    QString pixFmt;             // "yuv420p" / "p010le"
    QString reason;             // human readable explanation for the UI
};

struct SizeEstimate {
    qint64 videoBytesPerHour = 0;
    qint64 audioBytesPerHour = 0;
    qint64 bytesPerHour = 0;
    int videoKbps = 0;
    int audioKbps = 0;
    bool qualityMode = false;
};

class BitratePlanner {
public:
    // Bits per pixel per frame for a preset and codec. Used for estimates and
    // for the automatic bitrate mode.
    static double bitsPerPixel(QualityPreset preset, Codec codec, bool tenBit);

    // Target bitrate in kbit/s implied by a preset at the given resolution,
    // frame rate and codec. Always clamped to sane bounds.
    static int autoBitrateKbps(const VideoSettings &video);

    // Effective encoder settings for a given video config.
    static EncoderPlan plan(const VideoSettings &video, bool hardwareAvailable,
                            bool tenBitSupported);

    // Size per hour, used by the UI for "estimated file size".
    static SizeEstimate estimate(const VideoSettings &video, int audioKbpsPerTrack,
                                 int audioTracks);

    // Size for a chosen duration. Quality and variable bitrate modes are an
    // estimate, not a promise, because the encoder decides the real size.
    static qint64 bytesForDuration(const VideoSettings &video, int audioKbpsPerTrack,
                                   int audioTracks, double seconds);

    // Seconds until the configured max file size is reached, 0 if no cap.
    static qint64 secondsUntilSizeCap(const VideoSettings &video, qint64 capBytes);

    // Manual mode normalisation: bounds and target are made consistent.
    static void normalizeManual(VideoSettings &video);

    // Clamp helper used by the dynamic (adaptive) bitrate guard for streaming.
    static int clampBitrate(int kbps, const VideoSettings &video);

    // Quality value (CQ/CRF) per preset, codec and bitrate mode.
    static int qualityValue(QualityPreset preset, Codec codec, BitrateMode mode);

    // True when the mode lets the encoder choose the size, so an estimate is
    // only a guide.
    static bool isQualityDriven(BitrateMode mode)
    {
        return mode == BitrateMode::Quality || mode == BitrateMode::Auto
               || mode == BitrateMode::Vbr || mode == BitrateMode::Manual;
    }

    // NVENC preset (p1 fastest .. p7 slowest/best).
    static QString accelPreset(QualityPreset preset);

    // x264/x265 preset name.
    static QString softwarePreset(QualityPreset preset);

    // Reasonable upper bound for the resolution/codec combination, used to
    // validate settings before starting an encoder.
    static int maxWidth(Codec codec, bool tenBit);
    static int maxHeight(Codec codec, bool tenBit);
};

} // namespace nb
