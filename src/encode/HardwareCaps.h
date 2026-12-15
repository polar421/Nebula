// SPDX-License-Identifier: GPL-3.0-or-later
// Detects what this machine can actually encode. The result is used for the
// encoder plan and shown in Settings -> Diagnostics, so the app never promises
// a format the hardware cannot open.
#pragma once

#include "config/Config.h"

#include <QString>

namespace nb {

struct HardwareCaps {
    bool nvencH264 = false;
    bool nvencHevc = false;
    bool nvencHevc10 = false;
    bool nvencHevc4k120 = false;
    bool x265TenBit = false;
    // VA-API is probe-only. Detection is reported separately from usable
    // encoders; the encoding pipeline only implements NVENC and x264/x265.
    bool vaapiH264 = false;
    bool vaapiHevc = false;
    bool x264 = false;
    bool x265 = false;
    QString gpuName;
    QString driverVersion;
    QString note;

    // The single source of truth for usable hardware encoders. Probe-only
    // capabilities (VA-API) and unimplemented vendors (AMF, QSV) are excluded.
    bool usableHardware(Codec codec) const
    {
        return codec == Codec::H264 ? nvencH264 : nvencHevc;
    }
    bool hardwareAvailable(Codec codec) const { return usableHardware(codec); }
    bool vaapiDetected() const { return vaapiH264 || vaapiHevc; }
    bool vaapiUsable(Codec) const { return false; }
    bool softwareAvailable(Codec codec) const
    {
        return codec == Codec::H264 ? x264 : x265;
    }
    QString selectedEncoder(Codec codec) const
    {
        if (usableHardware(codec))
            return codec == Codec::HEVC ? QStringLiteral("nvenc_hevc") : QStringLiteral("nvenc_h264");
        return codec == Codec::HEVC ? QStringLiteral("x265") : QStringLiteral("x264");
    }
    bool tenBitAvailable(Codec codec) const
    {
        return codec == Codec::HEVC && nvencHevc10;
    }
    bool softwareTenBitAvailable(Codec codec) const
    {
        return codec == Codec::HEVC && x265TenBit;
    }
    QString encoderLabel(Codec codec) const
    {
        if (usableHardware(codec))
            return codec == Codec::HEVC ? QStringLiteral("NVENC HEVC") : QStringLiteral("NVENC H.264");
        if (!softwareAvailable(codec))
            return QStringLiteral("Unavailable");
        return codec == Codec::HEVC ? QStringLiteral("CPU x265") : QStringLiteral("CPU x264");
    }

    static HardwareCaps detect();
    static const HardwareCaps &cached();
    QString summary() const;
};

} // namespace nb
