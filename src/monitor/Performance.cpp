// SPDX-License-Identifier: GPL-3.0-or-later
#include "monitor/Performance.h"

#include <algorithm>

namespace nb {
namespace {

PerformanceRecommendation rec(const QString &code, const QString &severity, const QString &category,
                              const QString &title, const QString &message, const QString &suggestion)
{
    return PerformanceRecommendation{code, severity, category, title, message, suggestion};
}

int lowerStandardFps(int fps)
{
    if (fps > 90) return 90;
    if (fps > 60) return 60;
    if (fps > 48) return 48;
    if (fps > 30) return 30;
    if (fps > 24) return 24;
    return fps;
}

} // namespace

QVector<PerformanceRecommendation> buildPerformanceRecommendations(const PerformanceSnapshot &s)
{
    QVector<PerformanceRecommendation> out;
    const bool active = s.recording || s.streaming;
    const int encoderLag = std::max(s.recordingEncoderLag, s.streamingEncoderLag);
    const int encoderDropped = s.recordingDroppedFrames + s.streamingDroppedFrames
                               - s.streamingCaptureDroppedFrames;
    const double encodeMs = std::max(s.recordingEncodeMs, s.streamingEncodeMs);
    if (encoderLag >= 5 || (active && encoderDropped > 0 && encoderLag > 0)
        || (s.recording && s.recordingTargetFps > 0 && s.recordingFps > 0
            && s.recordingFps < s.recordingTargetFps * 0.85 && encodeMs > 8.0)) {
        const bool critical = encoderLag >= 15 || (s.streaming && s.streamingEncoderLag >= 15);
        out.append(rec(QStringLiteral("encoder_overloaded"),
                       critical ? QStringLiteral("critical") : QStringLiteral("warning"),
                       QStringLiteral("Encoder"), QStringLiteral("Encoder overloaded"),
                       QStringLiteral("Encoder lag is %1 frame(s), encode time %2 ms%3.")
                           .arg(encoderLag).arg(encodeMs, 0, 'f', 1)
                           .arg(s.recordingEncoder.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(s.recordingEncoder)),
                       QStringLiteral("Lower FPS, resolution or bitrate, or choose a hardware encoder. Auto optimization can apply a safe reduction at the next start.")));
    }
    const bool vramPressure = s.gpuAvailable && s.gpuMemoryTotalMb > 0
                              && double(s.gpuMemoryUsedMb) / double(s.gpuMemoryTotalMb) >= 0.92;
    if ((s.gpuAvailable && s.gpuPercent >= 90) || (s.gpuAvailable && s.gpuEncoderPercent >= 90) || vramPressure) {
        const bool critical = (s.gpuAvailable && s.gpuPercent >= 98) || vramPressure;
        out.append(rec(QStringLiteral("gpu_pressure"),
                       critical ? QStringLiteral("critical") : QStringLiteral("warning"),
                       QStringLiteral("GPU"), QStringLiteral("GPU resource pressure"),
                       s.gpuAvailable
                           ? QStringLiteral("GPU usage %1%, encoder %2%, VRAM %3/%4 MB.")
                                 .arg(s.gpuPercent).arg(s.gpuEncoderPercent)
                                 .arg(s.gpuMemoryUsedMb).arg(s.gpuMemoryTotalMb)
                           : QStringLiteral("GPU telemetry is not available on this driver, but encoder load is high."),
                       QStringLiteral("Close other GPU-heavy tools, reduce game graphics settings yourself, or use a lower capture resolution. Nebula never changes game settings.")));
    }
    if (s.memoryPercent >= 90.0) {
        out.append(rec(QStringLiteral("system_memory"),
                       s.memoryPercent >= 96.0 ? QStringLiteral("critical") : QStringLiteral("warning"),
                       QStringLiteral("Memory"), QStringLiteral("Insufficient available memory"),
                       QStringLiteral("System memory is %1% used (%2 of %3 MB).")
                           .arg(s.memoryPercent, 0, 'f', 0).arg(s.memoryUsedMb).arg(s.memoryTotalMb),
                       QStringLiteral("Close memory-heavy applications. Recording buffers are bounded, but low free memory can cause encoder or compositor stalls.")));
    }
    if (s.cpuPercent >= 90.0) {
        out.append(rec(QStringLiteral("cpu_pressure"),
                       s.cpuPercent >= 97.0 ? QStringLiteral("critical") : QStringLiteral("warning"),
                       QStringLiteral("CPU"), QStringLiteral("CPU usage is high"),
                       QStringLiteral("CPU usage is %1%.").arg(s.cpuPercent, 0, 'f', 0),
                       QStringLiteral("Prefer NVENC, VAAPI or another hardware encoder where available; software x264/x265 uses CPU cores that games need.")));
    }
    if (!s.diskWritable || (s.diskFreeBytes > 0 && s.diskFreeBytes < 2LL * 1024 * 1024 * 1024)
        || (s.recording && s.diskFreeBytes > 0 && s.diskFreeBytes < 10LL * 1024 * 1024 * 1024)) {
        out.append(rec(QStringLiteral("disk_space"),
                       !s.diskWritable || s.diskFreeBytes < 2LL * 1024 * 1024 * 1024
                           ? QStringLiteral("critical") : QStringLiteral("warning"),
                       QStringLiteral("Storage"), QStringLiteral("Insufficient disk space"),
                       !s.diskWritable
                           ? QStringLiteral("The recordings folder is not writable.")
                           : QStringLiteral("Only %1 GB free in the recordings folder.")
                                 .arg(double(s.diskFreeBytes) / (1024.0 * 1024.0 * 1024.0), 0, 'f', 1),
                       QStringLiteral("Free disk space or choose another recordings folder. Split recording limits file size, but completed parts still need space.")));
    }
    if (s.recording && s.diskWritable && s.recordingWriteMs > 25.0) {
        out.append(rec(QStringLiteral("disk_write_slow"), QStringLiteral("warning"),
                       QStringLiteral("Storage"), QStringLiteral("Slow recording writes"),
                       QStringLiteral("Muxer writes take %1 ms on average.").arg(s.recordingWriteMs, 0, 'f', 1),
                       QStringLiteral("Record to a faster drive or lower the recording bitrate/resolution to avoid dropped frames.")));
    }
    if (s.streaming
        && (s.streamReconnecting || !s.streamingError.isEmpty()
            || s.networkStability < 85.0 || s.streamingNetworkDroppedFrames > 0)) {
        out.append(rec(QStringLiteral("network_instability"),
                       s.streamReconnecting || s.networkStability < 70.0
                           ? QStringLiteral("critical") : QStringLiteral("warning"),
                       QStringLiteral("Network"), QStringLiteral("Network instability"),
                       s.streamReconnecting
                           ? QStringLiteral("The streaming connection is reconnecting.")
                           : QStringLiteral("Network stability %1%, upload %2 kbit/s, target %3 kbit/s%4.")
                                 .arg(s.networkStability, 0, 'f', 1)
                                 .arg(s.uploadKbps, 0, 'f', 0)
                                 .arg(s.streamingTargetKbps)
                                 .arg(s.streamingError.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(s.streamingError)),
                       QStringLiteral("Use a wired connection, lower the streaming bitrate or enable automatic bitrate. Safe live adjustment is available for streaming.")));
    }
    if (s.recording && s.captureRunning) {
        const bool lowFps = s.recordingTargetFps > 0 && s.recordingFps > 0
                            && s.recordingFps < s.recordingTargetFps * 0.85;
        if (s.recordingDroppedFrames > 0 || lowFps || s.captureLatencyMs > 50.0) {
            out.append(rec(QStringLiteral("capture_drops"),
                           lowFps ? QStringLiteral("warning") : QStringLiteral("warning"),
                           QStringLiteral("Capture"), QStringLiteral("Capture frame drops"),
                           QStringLiteral("Recording FPS %1 of %2, dropped frames %3, capture latency %4 ms.")
                               .arg(s.recordingFps, 0, 'f', 1).arg(s.recordingTargetFps)
                               .arg(s.recordingDroppedFrames).arg(s.captureLatencyMs, 0, 'f', 1),
                           QStringLiteral("Reduce capture resolution/FPS or close other capture consumers. Check that the selected monitor and portal are responsive.")));
        }
    }
    if (s.streaming && s.streamingCaptureDroppedFrames > 0) {
        out.append(rec(QStringLiteral("stream_capture_drops"), QStringLiteral("warning"),
                       QStringLiteral("Capture"), QStringLiteral("Streaming capture frame drops"),
                       QStringLiteral("Streaming capture dropped %1 frame(s).").arg(s.streamingCaptureDroppedFrames),
                       QStringLiteral("Lower streaming FPS/resolution or reduce encoder load.")));
    }
    if (!s.audioError.isEmpty() || (s.recording && s.audioRunning && s.audioChannels <= 0)
        || (s.recording && !s.audioRunning)) {
        out.append(rec(QStringLiteral("audio_problem"), QStringLiteral("warning"),
                       QStringLiteral("Audio"), QStringLiteral("Audio capture or synchronization problem"),
                       !s.audioError.isEmpty()
                           ? s.audioError
                           : (!s.audioRunning ? QStringLiteral("The audio engine is not running.")
                                              : QStringLiteral("No audio channels are available while recording.")),
                       QStringLiteral("Check PipeWire, the selected microphone/desktop nodes and audio routing. Audio tracks are timestamped; a stalled source can cause silence or sync drift.")));
    }
    if (!s.recordingError.isEmpty() || !s.streamingError.isEmpty()) {
        QStringList errs;
        if (!s.recordingError.isEmpty()) errs << s.recordingError;
        if (!s.streamingError.isEmpty()) errs << s.streamingError;
        out.append(rec(QStringLiteral("output_error"), QStringLiteral("critical"),
                       QStringLiteral("Output"), QStringLiteral("Output error reported"),
                       errs.join(QStringLiteral(" | ")).left(300),
                       QStringLiteral("Check the error details, storage and network. Completed recordings are kept; use diagnostics for component status.")));
    }
    if (s.vrActive && (!s.vrWarnings.isEmpty() || s.vrDroppedFrames > 0)) {
        out.append(rec(QStringLiteral("vr_performance"), QStringLiteral("warning"),
                       QStringLiteral("VR"), QStringLiteral("VR performance pressure"),
                       !s.vrWarnings.isEmpty()
                           ? s.vrWarnings.join(QStringLiteral(" "))
                           : QStringLiteral("VR capture dropped %1 frame(s).").arg(s.vrDroppedFrames),
                       QStringLiteral("Lower the mirror recording resolution/FPS. Nebula does not change WiVRn, OpenXR or game settings.")));
    }
    return out;
}

OptimizationDecision chooseAutoOptimization(const PerformanceSnapshot &s,
                                            const OptimizationSettings &o)
{
    OptimizationDecision d;
    if (!o.automatic || !s.recording && !s.streaming)
        return d;
    const int encoderLag = std::max(s.recordingEncoderLag, s.streamingEncoderLag);
    const bool encoderTrouble = encoderLag >= 8
                                || (s.recording && s.recordingDroppedFrames > 0 && encoderLag >= 3);

    // Live streaming network adaptation is the only change that can be applied
    // while an output is running; the main app handles the restart.
    if (s.streaming && o.allowBitrateReduction
        && (s.streamReconnecting || s.networkStability < 80.0)
        && s.streamingTargetKbps > 1200) {
        const int target = std::max(1200, int(s.streamingTargetKbps * 0.8));
        if (target < s.streamingTargetKbps) {
            d.apply = true;
            d.kind = QStringLiteral("stream_bitrate_live");
            d.intValue = target;
            d.reason = QStringLiteral("network stability %1% below 80%; reduce streaming bitrate from %2 to %3 kbit/s")
                           .arg(s.networkStability, 0, 'f', 0).arg(s.streamingTargetKbps).arg(target);
        }
        return d;
    }

    // Recording adjustments are applied to settings for the next start. They
    // never interrupt the current recording and are verified by re-reading the
    // stored settings after applySettings() in the caller.
    if (!s.recording || (!encoderTrouble && s.gpuPercent < 92 && s.cpuPercent < 95))
        return d;
    if (o.allowBitrateReduction && s.recordingModeBitrate && s.recordingBitrateKbps > 1500
        && (encoderTrouble || s.recordingDroppedFrames > 0)) {
        const int target = std::max(1000, int(s.recordingBitrateKbps * 0.8));
        if (target < s.recordingBitrateKbps) {
            d.apply = true;
            d.kind = QStringLiteral("recording_bitrate");
            d.intValue = target;
            d.reason = QStringLiteral("encoder/GPU pressure while recording; reduce recording bitrate from %1 to %2 kbit/s for the next start")
                           .arg(s.recordingBitrateKbps).arg(target);
            return d;
        }
    }
    if (o.allowFpsReduction && s.recordingFpsSetting > 30
        && (encoderTrouble || s.recordingDroppedFrames > 0)) {
        const int target = lowerStandardFps(s.recordingFpsSetting);
        if (target < s.recordingFpsSetting) {
            d.apply = true;
            d.kind = QStringLiteral("recording_fps");
            d.intValue = target;
            d.reason = QStringLiteral("capture/encoder pressure while recording; reduce recording FPS from %1 to %2 for the next start")
                           .arg(s.recordingFpsSetting).arg(target);
            return d;
        }
    }
    if (o.allowResolutionReduction && (encoderTrouble || s.recordingDroppedFrames > 0
                                       || s.gpuPercent >= 92 || s.cpuPercent >= 95)) {
        int targetW = 0, targetH = 0;
        if (s.recordingWidth >= 3600 && s.recordingHeight >= 2000) {
            targetW = 2560; targetH = 1440;
        } else if (s.recordingWidth >= 2500 && s.recordingHeight >= 1400) {
            targetW = 1920; targetH = 1080;
        } else if (s.recordingWidth >= 1900 && s.recordingHeight >= 1000) {
            targetW = 1280; targetH = 720;
        }
        if (targetW > 0) {
            d.apply = true;
            d.kind = QStringLiteral("recording_resolution");
            d.intValue = targetW * 100000 + targetH;
            d.reason = QStringLiteral("encoder/GPU pressure while recording; reduce recording resolution from %1x%2 to %3x%4 for the next start")
                           .arg(s.recordingWidth).arg(s.recordingHeight).arg(targetW).arg(targetH);
            return d;
        }
    }
    return d;
}

} // namespace nb
