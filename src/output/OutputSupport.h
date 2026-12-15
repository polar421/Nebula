// SPDX-License-Identifier: GPL-3.0-or-later
// Nebula - Phase 5 output validation, independent recording/streaming
// feasibility checks and error classification. Pure logic with no FFmpeg or
// capture objects so recording and streaming can be checked before either
// starts and tested without a GPU.
#pragma once

#include "config/Config.h"
#include "encode/HardwareCaps.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace nb {

struct ResourceSnapshot {
    bool monitorAvailable = false;
    double cpuPercent = -1.0;
    double memoryPercent = -1.0;
    qint64 memoryUsedMb = 0;
    qint64 memoryTotalMb = 0;
    bool gpuAvailable = false;
    int gpuPercent = -1;
    int gpuMemoryUsedMb = 0;
    int gpuMemoryTotalMb = 0;
    int gpuEncoderPercent = -1;
};

struct OutputAssessment {
    bool recordingSupported = true;
    bool streamingSupported = true;
    QString recordingError;
    QString streamingError;
    QStringList warnings;
    QStringList recommendations;
    QStringList limitations;
    double recordingPixelsPerSecond = 0.0;
    double streamingPixelsPerSecond = 0.0;
    double estimatedRecordingKbps = 0.0;
    double recordingMinutesFree = -1.0;
    bool hardwareRecording = false;
    bool hardwareStreaming = false;
    bool streamKeyConfigured = false;
    QString confidence = QStringLiteral("ready"); // ready, needs_testing, blocked
    QString summary;

    bool supported() const { return recordingSupported && streamingSupported; }
    bool ready(bool requireStreamKey = true) const
    {
        return recordingSupported && streamingSupported
               && (!requireStreamKey || streamKeyConfigured);
    }
    QJsonObject toJson() const;
};

// Validates recording video against the real encoder capabilities. It never
// changes values: unsupported settings produce an error and an explanation.
bool validateRecordingVideo(const VideoSettings &v, const HardwareCaps &caps,
                            QString *error, QStringList *warnings = nullptr);

// Maps a recording failure to a stable kind: encoder, disk, storage, capture,
// configuration or unknown.
QString classifyRecordingError(const QString &message);

// Checks the complete recording and streaming configurations separately, then
// estimates whether running both together is sensible on this machine. High
// combined load produces warnings and recommendations, never automatic changes.
OutputAssessment assessOutputs(const AppSettings &settings, const HardwareCaps &caps,
                               qint64 diskFreeBytes, bool requireStreamKey = false,
                               const ResourceSnapshot &resources = {});

} // namespace nb
