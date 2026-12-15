// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 7 performance analysis: pure recommendation and safe auto-optimization
// decisions. No game settings and no VR runtime settings are ever changed.
#pragma once

#include "config/Config.h"

#include <QString>
#include <QVector>

namespace nb {

struct PerformanceSnapshot {
    double cpuPercent = 0.0;
    double memoryPercent = 0.0;
    int memoryUsedMb = 0;
    int memoryTotalMb = 0;
    int gpuPercent = -1;
    int gpuEncoderPercent = -1;
    int gpuMemoryUsedMb = 0;
    int gpuMemoryTotalMb = 0;
    int gpuTempC = -1;
    bool gpuAvailable = false;

    bool recording = false;
    bool streaming = false;
    bool streamReconnecting = false;
    double recordingFps = 0.0;
    int recordingTargetFps = 0;
    int recordingDroppedFrames = 0;
    int recordingEncoderLag = 0;
    double recordingEncodeMs = 0.0;
    double recordingWriteMs = 0.0;
    QString recordingEncoder;
    QString recordingError;
    int recordingVideoKbps = 0;

    double streamingFps = 0.0;
    int streamingTargetFps = 0;
    int streamingDroppedFrames = 0;
    int streamingEncoderLag = 0;
    int streamingNetworkDroppedFrames = 0;
    int streamingCaptureDroppedFrames = 0;
    double streamingEncodeMs = 0.0;
    double networkStability = 100.0;
    double uploadKbps = 0.0;
    int streamingTargetKbps = 0;
    QString streamingError;

    bool captureRunning = false;
    double captureFps = 0.0;
    double captureLatencyMs = 0.0;
    int captureDroppedFrames = 0;

    int audioChannels = 0;
    bool audioRunning = false;
    QString audioError;

    bool diskWritable = true;
    qint64 diskFreeBytes = 0;
    bool recordingModeBitrate = false;
    int recordingWidth = 0;
    int recordingHeight = 0;
    int recordingFpsSetting = 0;
    int recordingBitrateKbps = 0;

    bool vrActive = false;
    QStringList vrWarnings;
    int vrDroppedFrames = 0;
    double vrFps = 0.0;
};

struct PerformanceRecommendation {
    QString code;
    QString severity; // info, warning, critical
    QString category;
    QString title;
    QString message;
    QString suggestion;
};

QVector<PerformanceRecommendation> buildPerformanceRecommendations(const PerformanceSnapshot &s);

struct OptimizationDecision {
    bool apply = false;
    QString kind; // stream_bitrate_live, recording_bitrate, recording_fps, recording_resolution
    int intValue = 0;
    QString reason;
};

OptimizationDecision chooseAutoOptimization(const PerformanceSnapshot &s,
                                            const OptimizationSettings &settings);

} // namespace nb
