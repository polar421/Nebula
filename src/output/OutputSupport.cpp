// SPDX-License-Identifier: GPL-3.0-or-later
#include "output/OutputSupport.h"

#include "config/BitratePlanner.h"
#include "core/Core.h"
#include "stream/StreamSupport.h"

#include <QFileInfo>
#include <QJsonArray>

#include <algorithm>
#include <cmath>

namespace nb {
namespace {

bool nvencPresetValid(const QString &p)
{
    return p == QStringLiteral("p1") || p == QStringLiteral("p2") || p == QStringLiteral("p3")
           || p == QStringLiteral("p4") || p == QStringLiteral("p5") || p == QStringLiteral("p6")
           || p == QStringLiteral("p7");
}

bool cpuPresetValid(const QString &p)
{
    static const QStringList names{
        QStringLiteral("ultrafast"), QStringLiteral("superfast"), QStringLiteral("veryfast"),
        QStringLiteral("faster"), QStringLiteral("fast"), QStringLiteral("medium"),
        QStringLiteral("slow"), QStringLiteral("slower"), QStringLiteral("veryslow"),
        QStringLiteral("placebo")};
    return names.contains(p);
}

} // namespace

QString classifyRecordingError(const QString &message)
{
    const QString m = message.toLower();
    auto has = [&m](const QString &n) { return m.contains(n); };
    if (has(QStringLiteral("no space")) || has(QStringLiteral("disk full"))
        || has(QStringLiteral("disk is full")) || has(QStringLiteral("enospc"))
        || has(QStringLiteral("not enough space")))
        return QStringLiteral("disk");
    if (has(QStringLiteral("capture source")))
        return QStringLiteral("capture");
    if (has(QStringLiteral("encoder")) || has(QStringLiteral("nvenc"))
        || has(QStringLiteral("x264")) || has(QStringLiteral("x265"))
        || has(QStringLiteral("invalid argument")) || has(QStringLiteral("level=")))
        return QStringLiteral("encoder");
    if (has(QStringLiteral("write")) || has(QStringLiteral("permission"))
        || has(QStringLiteral("read-only")) || has(QStringLiteral("read only"))
        || has(QStringLiteral("cannot create")) || has(QStringLiteral("i/o error")))
        return QStringLiteral("storage");
    if (has(QStringLiteral("config")) || has(QStringLiteral("folder"))
        || has(QStringLiteral("preset")) || has(QStringLiteral("settings")))
        return QStringLiteral("configuration");
    return QStringLiteral("unknown");
}

bool validateRecordingVideo(const VideoSettings &v, const HardwareCaps &caps,
                            QString *error, QStringList *warnings)
{
    auto bad = [error](const QString &m) {
        if (error)
            *error = m;
        return false;
    };
    if (v.width < 320 || v.height < 240 || v.width > 7680 || v.height > 4320)
        return bad(QStringLiteral("Recording resolution must be between 320x240 and 7680x4320."));
    if ((v.width & 1) || (v.height & 1))
        return bad(QStringLiteral("Width and height must be even numbers."));
    if (v.fps < 1 || v.fps > 240)
        return bad(QStringLiteral("Recording frame rate must be between 1 and 240 FPS."));

    const bool hwAvailable = caps.hardwareAvailable(v.codec);
    const bool swAvailable = v.codec == Codec::H264 ? caps.x264 : caps.x265;
    if (v.encoder == EncoderPreference::Hardware && !hwAvailable)
        return bad(v.codec == Codec::HEVC
                       ? QStringLiteral("Hardware HEVC encoding is not available on this machine. "
                                        "Choose automatic or software encoding.")
                       : QStringLiteral("Hardware H.264 encoding is not available on this machine. "
                                        "Choose automatic or software encoding."));
    if (v.encoder == EncoderPreference::Software && !swAvailable)
        return bad(v.codec == Codec::HEVC
                       ? QStringLiteral("The x265 software encoder is not available in this FFmpeg build.")
                       : QStringLiteral("The x264 software encoder is not available in this FFmpeg build."));
    if (v.encoder == EncoderPreference::Auto && !hwAvailable && !swAvailable)
        return bad(v.codec == Codec::HEVC
                       ? QStringLiteral("No HEVC encoder is available on this machine.")
                       : QStringLiteral("No H.264 encoder is available on this machine."));
    const bool hw = v.encoder == EncoderPreference::Hardware
                    || (v.encoder == EncoderPreference::Auto && hwAvailable);
    if (warnings && v.encoder == EncoderPreference::Auto && !hwAvailable && swAvailable)
        warnings->append(v.codec == Codec::HEVC
                             ? QStringLiteral("No hardware HEVC encoder is available; recording uses CPU x265.")
                             : QStringLiteral("No hardware H.264 encoder is available; recording uses CPU x264."));

    if (v.width >= 3840 && v.fps >= 120 && !caps.nvencHevc4k120)
        return bad(QStringLiteral("4K 120 FPS needs NVENC HEVC 4K120 support. "
                                  "This machine did not pass the 4K120 encoder probe."));
    if (v.width > 4096 && v.fps > 60)
        return bad(QStringLiteral("Recording wider than 4096 px supports at most 60 FPS. "
                                  "Lower the resolution or frame rate."));
    if (v.codec == Codec::H264 && v.width > 4096)
        return bad(QStringLiteral("H.264 recording supports up to 4096 px wide. "
                                  "Use HEVC for wider recordings."));
    if (v.codec == Codec::H264 && v.height > 2304)
        return bad(QStringLiteral("H.264 recording supports up to 2304 px high. "
                                  "Use HEVC for taller recordings."));
    if (v.codec == Codec::H264 && v.width >= 3840 && v.height >= 2160 && v.fps > 60)
        return bad(QStringLiteral("H.264 does not support above 4K 60 FPS here. "
                                  "Choose HEVC for 4K 120 FPS, or lower the frame rate."));

    if (v.tenBit) {
        if (v.codec != Codec::HEVC)
            return bad(QStringLiteral("10-bit colour needs HEVC. Change the codec to HEVC."));
        const bool tenBitOk = hw ? caps.tenBitAvailable(Codec::HEVC)
                                 : caps.softwareTenBitAvailable(Codec::HEVC);
        if (!tenBitOk)
            return bad(QStringLiteral("No 10-bit HEVC encoder is available for this encoder choice."));
    }

    const QString format = v.colorFormat.trimmed().toLower();
    if (!format.isEmpty()) {
        if (format != QStringLiteral("yuv420p") && format != QStringLiteral("p010le")
            && format != QStringLiteral("yuv420p10le"))
            return bad(QStringLiteral("Unsupported colour format: %1. "
                                      "Use yuv420p, p010le or yuv420p10le.").arg(v.colorFormat));
        const bool tenFormat = format == QStringLiteral("p010le")
                               || format == QStringLiteral("yuv420p10le");
        if (tenFormat && !v.tenBit)
            return bad(QStringLiteral("Colour format %1 is 10-bit. Enable 10-bit colour or use yuv420p.")
                           .arg(v.colorFormat));
        if (tenFormat && hw && format != QStringLiteral("p010le"))
            return bad(QStringLiteral("NVENC needs p010le for 10-bit recording, not %1.")
                           .arg(v.colorFormat));
        if (tenFormat && !hw && format != QStringLiteral("yuv420p10le"))
            return bad(QStringLiteral("Software HEVC needs yuv420p10le for 10-bit recording, not %1.")
                           .arg(v.colorFormat));
    }

    const QString preset = v.encoderPreset.trimmed();
    if (!preset.isEmpty()) {
        if (hw && !nvencPresetValid(preset))
            return bad(QStringLiteral("Encoder preset %1 is not an NVENC preset (p1-p7). "
                                      "Use p1-p7 or leave automatic.").arg(preset));
        if (!hw && !cpuPresetValid(preset))
            return bad(QStringLiteral("Encoder preset %1 is not a CPU (x264/x265) preset. "
                                      "Use ultrafast..placebo or leave automatic.").arg(preset));
    }

    if (v.mode == BitrateMode::Cbr || v.mode == BitrateMode::Vbr
        || v.mode == BitrateMode::Manual) {
        if (v.bitrateKbps < 500)
            return bad(QStringLiteral("This rate control mode needs a target bitrate of at least 500 kbit/s."));
        if (v.mode == BitrateMode::Vbr && v.maxBitrateKbps > 0
            && v.maxBitrateKbps < v.bitrateKbps)
            return bad(QStringLiteral("Maximum bitrate must not be smaller than the target."));
        if (v.minBitrateKbps > 0 && v.minBitrateKbps > v.bitrateKbps)
            return bad(QStringLiteral("Minimum bitrate must not be larger than the target."));
    }
    const bool qualityDriven = v.mode == BitrateMode::Quality || v.mode == BitrateMode::Auto;
    if (v.bitrateKbps > 100000 || (v.bitrateKbps < 100 && !(qualityDriven && v.bitrateKbps == 0)))
        return bad(QStringLiteral("Bitrate must be between 100 and 100000 kbit/s."));
    if (v.keyframeSeconds < 1 || v.keyframeSeconds > 10)
        return bad(QStringLiteral("Keyframe interval must be between 1 and 10 seconds."));
    if (v.maxFileSizeMb != 0 && v.maxFileSizeMb < 512)
        return bad(QStringLiteral("File splitting must be 0 (off) or at least 512 MB."));
    static const QStringList scaling{QStringLiteral("nearest"), QStringLiteral("bilinear"),
                                     QStringLiteral("bicubic"), QStringLiteral("lanczos")};
    if (!scaling.contains(v.scaling.toLower()))
        return bad(QStringLiteral("Scaling must be nearest, bilinear, bicubic or lanczos."));
    return true;
}

QJsonObject OutputAssessment::toJson() const
{
    auto stringArray = [](const QStringList &list) {
        QJsonArray a;
        for (const QString &s : list)
            a.append(s);
        return a;
    };
    QJsonObject o;
    o.insert(QStringLiteral("recording_supported"), recordingSupported);
    o.insert(QStringLiteral("streaming_supported"), streamingSupported);
    o.insert(QStringLiteral("stream_key_configured"), streamKeyConfigured);
    o.insert(QStringLiteral("recording_ready"), recordingSupported);
    o.insert(QStringLiteral("streaming_ready"), streamingSupported && streamKeyConfigured);
    o.insert(QStringLiteral("both_ready"), ready(true));
    o.insert(QStringLiteral("supported"), supported());
    o.insert(QStringLiteral("confidence"), confidence);
    o.insert(QStringLiteral("likely_reliable"), confidence == QStringLiteral("ready"));
    o.insert(QStringLiteral("recording_error"), recordingError);
    o.insert(QStringLiteral("streaming_error"), streamingError);
    o.insert(QStringLiteral("warnings"), stringArray(warnings));
    o.insert(QStringLiteral("recommendations"), stringArray(recommendations));
    o.insert(QStringLiteral("limitations"), stringArray(limitations));
    o.insert(QStringLiteral("recording_pixel_rate"), recordingPixelsPerSecond);
    o.insert(QStringLiteral("streaming_pixel_rate"), streamingPixelsPerSecond);
    o.insert(QStringLiteral("combined_pixel_rate"), recordingPixelsPerSecond + streamingPixelsPerSecond);
    o.insert(QStringLiteral("recording_encoder_kind"), hardwareRecording ? QStringLiteral("hardware")
                                                                         : QStringLiteral("software"));
    o.insert(QStringLiteral("streaming_encoder_kind"), hardwareStreaming ? QStringLiteral("hardware")
                                                                         : QStringLiteral("software"));
    o.insert(QStringLiteral("estimated_recording_kbps"), estimatedRecordingKbps);
    o.insert(QStringLiteral("recording_minutes_free"), recordingMinutesFree);
    o.insert(QStringLiteral("summary"), summary);
    return o;
}

OutputAssessment assessOutputs(const AppSettings &settings, const HardwareCaps &caps,
                               qint64 diskFreeBytes, bool requireStreamKey,
                               const ResourceSnapshot &resources)
{
    OutputAssessment a;
    const VideoSettings &rv = settings.recordingVideo;
    const VideoSettings &sv = settings.streamingVideo;

    QString recError;
    QStringList recWarnings;
    if (!validateRecordingVideo(rv, caps, &recError, &recWarnings)) {
        a.recordingSupported = false;
        a.recordingError = recError;
    } else {
        a.warnings.append(recWarnings);
    }
    QString audioError;
    if (a.recordingSupported && !validateAudioQuality(settings.recordingAudio, true, &audioError)) {
        a.recordingSupported = false;
        a.recordingError = QStringLiteral("Recording audio: %1").arg(audioError);
    }
    if (a.recordingSupported) {
        const QFileInfo dirInfo(settings.recordingsDir);
        if (dirInfo.exists() && (!dirInfo.isDir() || !dirInfo.isWritable())) {
            a.recordingSupported = false;
            a.recordingError = QStringLiteral("The recordings folder is not writable: %1")
                                   .arg(settings.recordingsDir);
        }
    }

    QString streamError;
    QStringList streamWarnings;
    const bool streamValid = StreamSupport::validateStream(settings, caps, requireStreamKey,
                                                           &streamError, &streamWarnings);
    a.streamKeyConfigured = !settings.stream.streamKey.trimmed().isEmpty();
    if (!streamValid) {
        a.streamingSupported = false;
        a.streamingError = streamError;
        if (requireStreamKey && !a.streamKeyConfigured)
            a.streamingError = QStringLiteral("No stream key is configured for the active destination.");
    } else {
        a.warnings.append(streamWarnings);
    }
    if (!a.streamKeyConfigured && a.streamingSupported) {
        a.warnings.append(QStringLiteral("The active destination has no stream key. "
                                         "Streaming settings are valid, but streaming cannot start until a key is stored."));
        if (a.recommendations.isEmpty())
            a.recommendations.append(QStringLiteral("Save a stream key for the active destination before going live."));
    }

    a.recordingPixelsPerSecond = double(rv.width) * double(rv.height) * double(rv.fps);
    a.streamingPixelsPerSecond = double(sv.width) * double(sv.height) * double(sv.fps);

    a.hardwareRecording = rv.encoder != EncoderPreference::Software
                          && caps.hardwareAvailable(rv.codec);
    a.hardwareStreaming = sv.encoder != EncoderPreference::Software
                          && caps.hardwareAvailable(sv.codec);
    if (rv.encoder == EncoderPreference::Software)
        a.hardwareRecording = false;
    if (sv.encoder == EncoderPreference::Software)
        a.hardwareStreaming = false;

    const int audioTracks = std::clamp(settings.recordingAudio.trackCount, 1, 4);
    const SizeEstimate estimate = BitratePlanner::estimate(
        rv, settings.recordingAudio.audioBitrateKbps, audioTracks);
    a.estimatedRecordingKbps = double(estimate.bytesPerHour) * 8.0 / 3600.0 / 1000.0;

    if (diskFreeBytes >= 0) {
        const qint64 reserve = 64LL * 1024 * 1024;
        if (diskFreeBytes < reserve && a.recordingSupported) {
            a.recordingSupported = false;
            a.recordingError = QStringLiteral("Not enough free disk space to record: %1 available. "
                                              "At least 64 MB is required.")
                                   .arg(humanBytes(diskFreeBytes));
        }
        if (estimate.bytesPerHour > 0 && diskFreeBytes > 0)
            a.recordingMinutesFree = double(diskFreeBytes) / (double(estimate.bytesPerHour) / 60.0);
        if (a.recordingSupported) {
            const qint64 warnThreshold = qint64(std::max(1, settings.lowSpaceWarningGb)) * 1024 * 1024 * 1024;
            if (diskFreeBytes < warnThreshold)
                a.warnings.append(QStringLiteral("Low disk space for recordings: %1 free. "
                                                 "The warning threshold is %2 GB.")
                                      .arg(humanBytes(diskFreeBytes))
                                      .arg(settings.lowSpaceWarningGb));
            if (a.recordingMinutesFree >= 0 && a.recordingMinutesFree < 10.0) {
                a.warnings.append(QStringLiteral("At the current recording settings the free disk space "
                                                 "is about %1 minutes of recording.")
                                      .arg(a.recordingMinutesFree, 0, 'f', 1));
                a.recommendations.append(QStringLiteral("Free disk space or lower the recording bitrate "
                                                        "before starting a long session."));
            }
        }
    }

    const double totalPixels = a.recordingPixelsPerSecond + a.streamingPixelsPerSecond;
    const double softwarePixels = (a.hardwareRecording ? 0.0 : a.recordingPixelsPerSecond)
                                  + (a.hardwareStreaming ? 0.0 : a.streamingPixelsPerSecond);
    if (a.recordingSupported && a.streamingSupported) {
        if (totalPixels >= 1.0e9) {
            a.warnings.append(QStringLiteral("High combined encoder load: recording %1x%2@%3 plus streaming "
                                             "%4x%5@%6 is about %7 billion pixels per second. "
                                             "Both outputs may run, but sustained performance is not guaranteed.")
                                  .arg(rv.width).arg(rv.height).arg(rv.fps)
                                  .arg(sv.width).arg(sv.height).arg(sv.fps)
                                  .arg(totalPixels / 1.0e9, 0, 'f', 2));
            a.recommendations.append(QStringLiteral("Run a short simultaneous test and watch encoder lag, "
                                                    "dropped frames and CPU/GPU load. Lower one output only "
                                                    "if the test shows problems."));
        }
        if (rv.width >= 3840 && rv.fps >= 120) {
            a.warnings.append(QStringLiteral("4K 120 FPS recording is near the top of this GPU's NVENC range. "
                                             "Simultaneous streaming adds another encoder session."));
        }
        if (softwarePixels >= 250.0e6) {
            a.warnings.append(QStringLiteral("A software encoder is handling heavy pixel throughput "
                                             "(%1 million pixels per second). This can use many CPU cores and "
                                             "cause drops in the other output.")
                                  .arg(softwarePixels / 1.0e6, 0, 'f', 0));
            a.recommendations.append(QStringLiteral("Use hardware encoding for this output, or lower its "
                                                    "resolution or frame rate."));
        }
        if (!a.hardwareRecording && !a.hardwareStreaming)
            a.warnings.append(QStringLiteral("Both outputs use CPU encoding. Running two software encoders "
                                             "at once often cannot keep real time."));
    }

    if (resources.monitorAvailable) {
        if (resources.cpuPercent >= 85.0)
            a.warnings.append(QStringLiteral("CPU usage is already %1% before starting.").arg(resources.cpuPercent, 0, 'f', 0));
        if (resources.memoryPercent >= 90.0)
            a.warnings.append(QStringLiteral("System memory usage is already %1%.").arg(resources.memoryPercent, 0, 'f', 0));
        if (resources.gpuAvailable && resources.gpuMemoryTotalMb > 0
            && resources.gpuMemoryUsedMb >= resources.gpuMemoryTotalMb * 0.92)
            a.warnings.append(QStringLiteral("GPU memory is already %1% full.")
                                  .arg(double(resources.gpuMemoryUsedMb) * 100.0
                                       / double(resources.gpuMemoryTotalMb), 0, 'f', 0));
        if (resources.gpuAvailable && resources.gpuEncoderPercent >= 85)
            a.warnings.append(QStringLiteral("The GPU video encoder is already %1% busy.")
                                  .arg(resources.gpuEncoderPercent));
    }

    a.limitations.append(QStringLiteral("One shared capture pipeline feeds both outputs at %1x%2 and %3 FPS "
                                        "(the highest resolution and frame rate requested). Each encoder scales "
                                        "and selects frames for its own output.")
                             .arg(std::max(rv.width, sv.width))
                             .arg(std::max(rv.height, sv.height))
                             .arg(std::max(rv.fps, sv.fps)));
    a.limitations.append(QStringLiteral("Changing an active output's resolution, frame rate or codec takes "
                                        "effect at the next start of that output."));
    a.limitations.append(QStringLiteral("The check uses static hardware probes and encoder load estimates. "
                                        "It cannot promise sustained real-time performance for a given combination."));

    if (!a.recordingSupported || !a.streamingSupported) {
        a.confidence = QStringLiteral("blocked");
        if (!a.recordingSupported && !a.streamingSupported)
            a.summary = QStringLiteral("Both configurations need changes before they can start.");
        else if (!a.recordingSupported)
            a.summary = QStringLiteral("Streaming settings are valid, but recording cannot start.");
        else
            a.summary = QStringLiteral("Recording settings are valid, but streaming cannot start.");
    } else if (!a.warnings.isEmpty() || !a.streamKeyConfigured) {
        a.confidence = QStringLiteral("needs_testing");
        a.summary = QStringLiteral("Both configurations are individually supported, but the combination has "
                                   "warnings or is not fully configured. Check the warnings before starting.");
    } else {
        a.confidence = QStringLiteral("ready");
        a.summary = QStringLiteral("Both configurations are supported and no resource warning was found.");
    }
    return a;
}

} // namespace nb
