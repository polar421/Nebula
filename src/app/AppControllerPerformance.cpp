// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 7 performance manager, hardware capabilities, diagnostics helpers,
// safe auto optimization and real benchmarks using the production capture,
// audio, encoder and output engines.
#include "app/AppController.h"

#include "core/Core.h"
#include "monitor/Performance.h"
#include "output/Remux.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSize>
#include <QSysInfo>
#include <QThread>
#include <QUrl>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <memory>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
}

namespace nb {
namespace {

void pumpEvents(int ms)
{
    const qint64 until = QDateTime::currentMSecsSinceEpoch() + qMax(0, ms);
    do {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        if (QDateTime::currentMSecsSinceEpoch() < until)
            QThread::msleep(5);
    } while (QDateTime::currentMSecsSinceEpoch() < until);
}

QString readCpuModel()
{
    QFile f(QStringLiteral("/proc/cpuinfo"));
    if (!f.open(QIODevice::ReadOnly))
        return QStringLiteral("Unknown CPU");
    while (!f.atEnd()) {
        const QByteArray line = f.readLine();
        if (line.startsWith("model name")) {
            const int colon = line.indexOf(':');
            if (colon >= 0)
                return QString::fromUtf8(line.mid(colon + 1).trimmed());
        }
    }
    return QStringLiteral("Unknown CPU");
}

QStringList readCpuFlags()
{
    QFile f(QStringLiteral("/proc/cpuinfo"));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    while (!f.atEnd()) {
        const QByteArray line = f.readLine();
        if (line.startsWith("flags")) {
            const int colon = line.indexOf(':');
            if (colon >= 0) {
                const QStringList all = QString::fromUtf8(line.mid(colon + 1)).trimmed().split(QLatin1Char(' '), Qt::SkipEmptyParts);
                QStringList picked;
                for (const QString &wanted : {QStringLiteral("avx"), QStringLiteral("avx2"),
                                              QStringLiteral("avx512f"), QStringLiteral("aes"),
                                              QStringLiteral("sse4_2")}) {
                    if (all.contains(wanted))
                        picked << wanted;
                }
                return picked;
            }
        }
    }
    return {};
}

qint64 totalMemoryMb()
{
    const qint64 kb = memoryTotalKb();
    return kb > 0 ? kb / 1024 : 0;
}

QString gpuVendor(const HardwareCaps &caps, const GpuStats &gpu)
{
    const QString name = (caps.gpuName + QLatin1Char(' ') + gpu.name + QLatin1Char(' ') + gpu.driver).toLower();
    if (name.contains(QStringLiteral("nvidia")) || name.contains(QStringLiteral("geforce"))
        || name.contains(QStringLiteral("quadro")) || name.contains(QStringLiteral("rtx"))
        || name.contains(QStringLiteral("gtx")) || caps.nvencH264 || caps.nvencHevc)
        return QStringLiteral("NVIDIA");
    if (name.contains(QStringLiteral("amd")) || name.contains(QStringLiteral("radeon"))
        || name.contains(QStringLiteral("ati ")))
        return QStringLiteral("AMD");
    if (name.contains(QStringLiteral("intel")))
        return QStringLiteral("Intel");
    return QStringLiteral("Unknown");
}

AudioProfile silentAudioProfile()
{
    AudioProfile p;
    p.micEnabled = false;
    p.desktopEnabled = false;
    p.appsEnabled = false;
    p.apps.clear();
    p.extraMics.clear();
    p.trackCount = 1;
    p.tracks = {{true, true, true}, {false, false, false}, {false, false, false}, {false, false, false}};
    p.micMuted = true;
    p.audioCodec = QStringLiteral("aac");
    p.audioSampleRate = 48000;
    p.audioChannels = 2;
    p.audioBitrateKbps = 128;
    return p;
}

bool parseBenchmarkVideo(const QVariantMap &options, const AppSettings &base,
                         const HardwareCaps &caps, VideoSettings *out, QString *error)
{
    VideoSettings v = base.recordingVideo;
    v.width = options.value(QStringLiteral("width"), v.width).toInt();
    v.height = options.value(QStringLiteral("height"), v.height).toInt();
    v.fps = options.value(QStringLiteral("fps"), v.fps).toInt();
    if (v.width < 16 || v.height < 16 || v.width > 7680 || v.height > 4320) {
        if (error) *error = QStringLiteral("Benchmark width/height must be between 16 and 7680/4320.");
        return false;
    }
    if (v.width % 2 || v.height % 2) {
        if (error) *error = QStringLiteral("Benchmark width and height must be even.");
        return false;
    }
    if (v.fps < 1 || v.fps > 240) {
        if (error) *error = QStringLiteral("Benchmark FPS must be between 1 and 240.");
        return false;
    }
    const QString codec = options.value(QStringLiteral("codec")).toString().toLower();
    if (!codec.isEmpty()) {
        if (codec == QStringLiteral("hevc") || codec == QStringLiteral("h265"))
            v.codec = Codec::HEVC;
        else if (codec == QStringLiteral("h264") || codec == QStringLiteral("avc"))
            v.codec = Codec::H264;
        else {
            if (error) *error = QStringLiteral("Benchmark codec must be h264 or hevc.");
            return false;
        }
    }
    const QString mode = options.value(QStringLiteral("bitrate_mode"), options.value(QStringLiteral("mode")).toString()).toString().toLower();
    if (!mode.isEmpty()) {
        if (mode == QStringLiteral("quality") || mode == QStringLiteral("auto")) v.mode = BitrateMode::Quality;
        else if (mode == QStringLiteral("cbr")) v.mode = BitrateMode::Cbr;
        else if (mode == QStringLiteral("vbr") || mode == QStringLiteral("manual")) v.mode = BitrateMode::Vbr;
        else {
            if (error) *error = QStringLiteral("Benchmark bitrate_mode must be quality, cbr or vbr.");
            return false;
        }
    }
    if (options.contains(QStringLiteral("bitrate_kbps")))
        v.bitrateKbps = std::max(100, options.value(QStringLiteral("bitrate_kbps")).toInt());
    const QString quality = options.value(QStringLiteral("quality")).toString().toLower();
    if (!quality.isEmpty()) {
        if (quality == QStringLiteral("small") || quality == QStringLiteral("smallfiles")) v.quality = QualityPreset::SmallFiles;
        else if (quality == QStringLiteral("balanced")) v.quality = QualityPreset::Balanced;
        else if (quality == QStringLiteral("high")) v.quality = QualityPreset::HighQuality;
        else if (quality == QStringLiteral("maximum") || quality == QStringLiteral("max")) v.quality = QualityPreset::Maximum;
        else {
            if (error) *error = QStringLiteral("Benchmark quality must be small, balanced, high or maximum.");
            return false;
        }
    }
    const QString encoder = options.value(QStringLiteral("encoder")).toString().toLower();
    if (!encoder.isEmpty()) {
        if (encoder == QStringLiteral("auto")) v.encoder = EncoderPreference::Auto;
        else if (encoder == QStringLiteral("hardware") || encoder == QStringLiteral("nvenc")) v.encoder = EncoderPreference::Hardware;
        else if (encoder == QStringLiteral("software") || encoder == QStringLiteral("cpu")) v.encoder = EncoderPreference::Software;
        else {
            if (error) *error = QStringLiteral("Benchmark encoder must be auto, hardware or software.");
            return false;
        }
    }
    v.tenBit = false;
    v.colorFormat.clear();
    v.cropLeft = v.cropTop = v.cropRight = v.cropBottom = 0;
    v.aspectRatio = QStringLiteral("source");
    v.maxFileSizeMb = 0;
    if (v.encoder == EncoderPreference::Hardware && !caps.hardwareAvailable(v.codec)) {
        if (error) {
            *error = QStringLiteral("Hardware encoding for %1 is not available on this system. %2")
                         .arg(codecName(v.codec), caps.note.isEmpty() ? caps.summary() : caps.note);
        }
        return false;
    }
    if (v.codec == Codec::HEVC && !caps.hardwareAvailable(Codec::HEVC) && v.encoder == EncoderPreference::Hardware) {
        if (error) *error = QStringLiteral("HEVC hardware encoding requires NVENC on this build.");
        return false;
    }
    if ((v.codec == Codec::HEVC && v.encoder == EncoderPreference::Software && !caps.x265)
        || (v.codec == Codec::H264 && v.encoder == EncoderPreference::Software && !caps.x264)) {
        if (error) *error = QStringLiteral("The requested software encoder is not available in this FFmpeg build.");
        return false;
    }
    if (!caps.hardwareAvailable(v.codec) && v.encoder == EncoderPreference::Auto
        && ((v.codec == Codec::HEVC && !caps.x265) || (v.codec == Codec::H264 && !caps.x264))) {
        if (error) *error = QStringLiteral("No encoder is available for %1.").arg(codecName(v.codec));
        return false;
    }
    *out = v;
    return true;
}

VideoFrame makePatternFrame(int width, int height)
{
    VideoFrame f;
    f.width = width;
    f.height = height;
    f.stride = width * 4;
    f.format = FrameFormat::BGRX;
    f.pixels.resize(size_t(f.stride) * size_t(height));
    const int bars = 8;
    for (int y = 0; y < height; ++y) {
        uint8_t *row = f.pixels.data() + size_t(y) * size_t(f.stride);
        for (int x = 0; x < width; ++x) {
            const int bar = (x * bars) / std::max(1, width);
            const int shade = 40 + 24 * bar + (y * 40) / std::max(1, height);
            row[x * 4 + 0] = uint8_t(shade % 256);
            row[x * 4 + 1] = uint8_t((shade * 2 + 30) % 256);
            row[x * 4 + 2] = uint8_t((255 - shade) % 256);
            row[x * 4 + 3] = 255;
        }
    }
    f.source = QStringLiteral("benchmark-pattern");
    return f;
}

QVariantMap benchmarkToMap(const BenchmarkResult &b)
{
    QVariantMap m;
    m[QStringLiteral("id")] = b.id;
    m[QStringLiteral("kind")] = b.kind;
    m[QStringLiteral("label")] = b.label;
    m[QStringLiteral("timestamp")] = b.timestamp;
    m[QStringLiteral("config_summary")] = b.configSummary;
    m[QStringLiteral("encoder")] = b.encoder;
    m[QStringLiteral("duration_seconds")] = b.durationSeconds;
    m[QStringLiteral("average_fps")] = b.averageFps;
    m[QStringLiteral("minimum_fps")] = b.minimumFps;
    m[QStringLiteral("minimum_fps_note")] = b.minimumFps > 0.0
        ? QString() : QStringLiteral("Minimum FPS is not measured for this benchmark kind.");
    m[QStringLiteral("recording_kbps")] = b.recordingKbps;
    m[QStringLiteral("cpu_percent")] = b.cpuPercent;
    m[QStringLiteral("gpu_percent")] = b.gpuPercent;
    m[QStringLiteral("gpu_encoder_percent")] = b.gpuEncoderPercent;
    m[QStringLiteral("gpu_memory_used_mb")] = b.gpuMemoryUsedMb;
    m[QStringLiteral("dropped_frames")] = b.droppedFrames;
    m[QStringLiteral("encoder_lag_frames")] = b.encoderLagFrames;
    m[QStringLiteral("file_size_bytes")] = double(b.fileSizeBytes);
    m[QStringLiteral("width")] = b.width;
    m[QStringLiteral("height")] = b.height;
    m[QStringLiteral("fps")] = b.fps;
    m[QStringLiteral("codec")] = b.codec;
    m[QStringLiteral("errors")] = b.errors;
    m[QStringLiteral("ok")] = b.errors.isEmpty();
    m[QStringLiteral("disclaimer")] = QStringLiteral("Measured with a controlled test pattern and synthetic or silent audio. Real games, compositors, VR runtimes and network conditions can perform differently.");
    return m;
}

} // namespace

QVariantMap AppController::hardwareCapabilities() const
{
    const GpuStats &gpu = m_monitor.gpu();
    const QString vendor = gpuVendor(m_caps, gpu);
    QVariantList encoders;
    encoders.append(QVariantMap{{QStringLiteral("id"), QStringLiteral("nvenc_h264")},
                                {QStringLiteral("name"), QStringLiteral("NVIDIA NVENC H.264")},
                                {QStringLiteral("vendor"), QStringLiteral("NVIDIA")},
                                {QStringLiteral("kind"), QStringLiteral("hardware")},
                                {QStringLiteral("available"), m_caps.nvencH264}});
    encoders.append(QVariantMap{{QStringLiteral("id"), QStringLiteral("nvenc_hevc")},
                                {QStringLiteral("name"), QStringLiteral("NVIDIA NVENC HEVC")},
                                {QStringLiteral("vendor"), QStringLiteral("NVIDIA")},
                                {QStringLiteral("kind"), QStringLiteral("hardware")},
                                {QStringLiteral("available"), m_caps.nvencHevc}});
    encoders.append(QVariantMap{{QStringLiteral("id"), QStringLiteral("x264")},
                                {QStringLiteral("name"), QStringLiteral("CPU x264")},
                                {QStringLiteral("vendor"), QStringLiteral("Software")},
                                {QStringLiteral("kind"), QStringLiteral("software")},
                                {QStringLiteral("available"), m_caps.x264}});
    encoders.append(QVariantMap{{QStringLiteral("id"), QStringLiteral("x265")},
                                {QStringLiteral("name"), QStringLiteral("CPU x265")},
                                {QStringLiteral("vendor"), QStringLiteral("Software")},
                                {QStringLiteral("kind"), QStringLiteral("software")},
                                {QStringLiteral("available"), m_caps.x265}});
    encoders.append(QVariantMap{{QStringLiteral("id"), QStringLiteral("vaapi")},
                                {QStringLiteral("name"), QStringLiteral("VAAPI probe")},
                                {QStringLiteral("vendor"), QStringLiteral("AMD/Intel")},
                                {QStringLiteral("kind"), QStringLiteral("probe_only")},
                                {QStringLiteral("detected"), m_caps.vaapiDetected()},
                                {QStringLiteral("available"), false},
                                {QStringLiteral("usable"), false},
                                {QStringLiteral("usable_h264"), false},
                                {QStringLiteral("usable_hevc"), false},
                                {QStringLiteral("note"), QStringLiteral("Capability probe only. The encoding pipeline does not use VAAPI as an encoder; AMD AMF and Intel QSV are not implemented. Use x264/x265 on those systems.")}});

    QVariantList codecs;
    codecs.append(QVariantMap{
        {QStringLiteral("name"), QStringLiteral("H.264")},
        {QStringLiteral("available"), m_caps.nvencH264 || m_caps.x264},
        {QStringLiteral("hardware_nvenc"), m_caps.nvencH264},
        {QStringLiteral("software_x264"), m_caps.x264},
        {QStringLiteral("formats"), QStringList{QStringLiteral("yuv420p")}},
        {QStringLiteral("resolutions"), m_caps.nvencH264 ? QStringLiteral("up to 4096x4096") : QStringLiteral("up to 4096x2304 (software)")}});
    codecs.append(QVariantMap{
        {QStringLiteral("name"), QStringLiteral("HEVC / H.265")},
        {QStringLiteral("available"), m_caps.nvencHevc || m_caps.x265},
        {QStringLiteral("hardware_nvenc"), m_caps.nvencHevc},
        {QStringLiteral("software_x265"), m_caps.x265},
        {QStringLiteral("ten_bit"), m_caps.nvencHevc10 || m_caps.x265TenBit},
        {QStringLiteral("formats"), [this]() {
            QStringList f{QStringLiteral("yuv420p")};
            if (m_caps.nvencHevc10) f << QStringLiteral("p010le");
            if (m_caps.x265TenBit) f << QStringLiteral("yuv420p10le");
            return f;
        }()},
        {QStringLiteral("resolutions"), m_caps.nvencHevc ? QStringLiteral("up to 8192x4320") : QStringLiteral("up to 8192x4320 (software)")}});

    QVariantList resolutions;
    for (const QSize &s : {QSize(1280, 720), QSize(1920, 1080), QSize(2560, 1440),
                           QSize(3840, 2160), QSize(7680, 4320)}) {
        QVariantMap r{{QStringLiteral("width"), s.width()}, {QStringLiteral("height"), s.height()}};
        r[QStringLiteral("h264_supported")] = s.width() <= 4096;
        r[QStringLiteral("hevc_supported")] = m_caps.nvencHevc || m_caps.x265;
        r[QStringLiteral("h264_120fps_supported")] = m_caps.nvencH264 && s.width() <= 4096;
        r[QStringLiteral("hevc_120fps_supported")] = m_caps.nvencHevc4k120 || (m_caps.x265 && s.width() <= 4096);
        resolutions.append(r);
    }
    QVariantList frameRates{24, 30, 48, 50, 60, 90, 120, 144, 240};
    QStringList presets;
    if (m_caps.nvencH264 || m_caps.nvencHevc)
        presets << QStringLiteral("p1") << QStringLiteral("p2") << QStringLiteral("p3") << QStringLiteral("p4")
                << QStringLiteral("p5") << QStringLiteral("p6") << QStringLiteral("p7");
    if (m_caps.x264 || m_caps.x265) {
        for (const QString &p : {QStringLiteral("ultrafast"), QStringLiteral("superfast"),
                                 QStringLiteral("veryfast"), QStringLiteral("faster"),
                                 QStringLiteral("fast"), QStringLiteral("medium"),
                                 QStringLiteral("slow"), QStringLiteral("slower"), QStringLiteral("veryslow")})
            presets << p;
    }

    const QString gpuModel = !m_caps.gpuName.isEmpty() ? m_caps.gpuName
                                                       : (gpu.name.isEmpty() ? QStringLiteral("Not detected") : gpu.name);
    const QString gpuDriver = !m_caps.driverVersion.isEmpty() ? m_caps.driverVersion
                                                             : (gpu.driver.isEmpty() ? QStringLiteral("Unknown") : gpu.driver);
    QVariantMap m;
    m[QStringLiteral("gpu")] = QVariantMap{
        {QStringLiteral("vendor"), vendor},
        {QStringLiteral("model"), gpuModel},
        {QStringLiteral("name"), gpuModel},
        {QStringLiteral("driver"), gpuDriver},
        {QStringLiteral("memory_total_mb"), std::max(gpu.memoryTotalMb, m_caps.nvencH264 ? gpu.memoryTotalMb : 0)},
        {QStringLiteral("memory_source"), gpu.available || gpu.memoryTotalMb > 0 ? QStringLiteral("NVML/nvidia-smi") : QStringLiteral("Unavailable for this driver/vendor")},
        {QStringLiteral("telemetry_available"), gpu.available},
        {QStringLiteral("telemetry_source"), gpu.source}};
    m[QStringLiteral("vendor")] = vendor;
    m[QStringLiteral("model")] = gpuModel;
    m[QStringLiteral("driver")] = gpuDriver;
    m[QStringLiteral("encoders")] = encoders;
    m[QStringLiteral("codecs")] = codecs;
    m[QStringLiteral("presets")] = presets;
    m[QStringLiteral("quality_presets")] = QStringList{QStringLiteral("small"), QStringLiteral("balanced"),
                                                       QStringLiteral("high"), QStringLiteral("maximum")};
    m[QStringLiteral("rate_control")] = QStringList{QStringLiteral("quality"), QStringLiteral("cbr"), QStringLiteral("vbr")};
    m[QStringLiteral("formats")] = [this]() {
        QStringList f{QStringLiteral("yuv420p")};
        if (m_caps.nvencHevc10) f << QStringLiteral("p010le");
        if (m_caps.x265TenBit) f << QStringLiteral("yuv420p10le");
        return f;
    }();
    m[QStringLiteral("resolutions")] = resolutions;
    m[QStringLiteral("frame_rates")] = frameRates;
    m[QStringLiteral("max_fps")] = 240;
    m[QStringLiteral("max_width")] = 8192;
    m[QStringLiteral("max_height")] = 4320;
    m[QStringLiteral("nvenc_selected")] = m_caps.hardwareAvailable(Codec::H264) || m_caps.hardwareAvailable(Codec::HEVC);
    m[QStringLiteral("hardware_encoding_available")] = m_caps.nvencH264 || m_caps.nvencHevc;
    m[QStringLiteral("vaapi_probe_h264")] = m_caps.vaapiH264;
    m[QStringLiteral("vaapi_probe_hevc")] = m_caps.vaapiHevc;
    m[QStringLiteral("vaapi_note")] = QStringLiteral("VAAPI is probed for capability reporting only; it is not used for encoding in this build. AMD AMF and Intel Quick Sync are not implemented.");
    m[QStringLiteral("session_limits")] = QVariantMap{
        {QStringLiteral("detectable"), false},
        {QStringLiteral("max_concurrent_nvenc_sessions"), 0},
        {QStringLiteral("note"), QStringLiteral("Consumer NVENC concurrent-session limits are driver and GPU dependent and are not reliably exposed to applications. Run the simultaneous recording + localhost streaming benchmark to test one recording and one stream on this machine.")}};
    QVariantMap cpu;
    cpu[QStringLiteral("model")] = readCpuModel();
    cpu[QStringLiteral("architecture")] = QSysInfo::currentCpuArchitecture();
    cpu[QStringLiteral("logical_cores")] = QThread::idealThreadCount();
    cpu[QStringLiteral("flags")] = readCpuFlags();
    m[QStringLiteral("cpu")] = cpu;
    m[QStringLiteral("memory_total_mb")] = totalMemoryMb();
    m[QStringLiteral("system_memory_mb")] = totalMemoryMb();
    m[QStringLiteral("summary")] = m_caps.summary();
    m[QStringLiteral("note")] = m_caps.note;
    m[QStringLiteral("notes")] = QStringList{
        m_caps.note,
        QStringLiteral("Hardware encoding currently uses NVIDIA NVENC when available, with x264/x265 as the software fallback. AMD AMF and Intel QSV are not implemented; VAAPI is only probed."),
        QStringLiteral("GPU telemetry (utilization, encoder load, VRAM) is implemented through NVML/nvidia-smi. AMD and Intel GPU telemetry is not implemented.")};
    m[QStringLiteral("detected_at")] = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    m[QStringLiteral("ready")] = m_capsReady;
    return m;
}

QVariantMap AppController::encoderCapabilities() const
{
    QVariantMap caps = hardwareCapabilities();
    QVariantMap m;
    m[QStringLiteral("encoders")] = caps.value(QStringLiteral("encoders"));
    m[QStringLiteral("codecs")] = caps.value(QStringLiteral("codecs"));
    m[QStringLiteral("presets")] = caps.value(QStringLiteral("presets"));
    m[QStringLiteral("formats")] = caps.value(QStringLiteral("formats"));
    m[QStringLiteral("resolutions")] = caps.value(QStringLiteral("resolutions"));
    m[QStringLiteral("frame_rates")] = caps.value(QStringLiteral("frame_rates"));
    m[QStringLiteral("quality_presets")] = caps.value(QStringLiteral("quality_presets"));
    m[QStringLiteral("rate_control")] = caps.value(QStringLiteral("rate_control"));
    m[QStringLiteral("session_limits")] = caps.value(QStringLiteral("session_limits"));
    m[QStringLiteral("gpu")] = caps.value(QStringLiteral("gpu"));
    m[QStringLiteral("nvenc_h264")] = m_caps.nvencH264;
    m[QStringLiteral("nvenc_hevc")] = m_caps.nvencHevc;
    m[QStringLiteral("nvenc_hevc_10bit")] = m_caps.nvencHevc10;
    m[QStringLiteral("nvenc_hevc_4k120")] = m_caps.nvencHevc4k120;
    m[QStringLiteral("vaapi_probe_h264")] = m_caps.vaapiH264;
    m[QStringLiteral("vaapi_probe_hevc")] = m_caps.vaapiHevc;
    m[QStringLiteral("x264")] = m_caps.x264;
    m[QStringLiteral("x265")] = m_caps.x265;
    m[QStringLiteral("x265_10bit")] = m_caps.x265TenBit;
    m[QStringLiteral("selected_for_h264")] = m_caps.encoderLabel(Codec::H264);
    m[QStringLiteral("selected_for_hevc")] = m_caps.encoderLabel(Codec::HEVC);
    m[QStringLiteral("summary")] = m_caps.summary();
    m[QStringLiteral("note")] = m_caps.note;
    m[QStringLiteral("vaapi_note")] = caps.value(QStringLiteral("vaapi_note"));
    m[QStringLiteral("hardware_encoding_available")] = m_caps.nvencH264 || m_caps.nvencHevc;
    return m;
}

PerformanceSnapshot AppController::performanceSnapshot() const
{
    PerformanceSnapshot s;
    s.cpuPercent = m_monitor.cpuPercent();
    s.memoryPercent = m_monitor.memoryPercent();
    s.memoryUsedMb = int(m_monitor.memoryUsedMb());
    s.memoryTotalMb = int(m_monitor.memoryTotalMb());
    s.gpuPercent = m_monitor.gpuPercent();
    s.gpuEncoderPercent = m_monitor.gpuEncoderPercent();
    s.gpuMemoryUsedMb = m_monitor.gpuMemoryUsedMb();
    s.gpuMemoryTotalMb = m_monitor.gpuMemoryTotalMb();
    s.gpuTempC = m_monitor.gpuTempC();
    s.gpuAvailable = m_monitor.gpuAvailable();

    const MediaSession::Stats rec = recordingStats();
    const MediaSession::Stats stream = streamStats();
    s.recording = isRecording();
    s.streaming = isStreaming() || m_streamReconnecting;
    s.streamReconnecting = m_streamReconnecting;
    const VideoSettings rv = vrModeActive() ? m_settings.vr.video : m_settings.recordingVideo;
    s.recordingTargetFps = rv.fps;
    s.recordingWidth = rv.width;
    s.recordingHeight = rv.height;
    s.recordingFpsSetting = rv.fps;
    s.recordingBitrateKbps = rv.bitrateKbps;
    s.recordingModeBitrate = rv.mode == BitrateMode::Cbr || rv.mode == BitrateMode::Vbr
                             || rv.mode == BitrateMode::Manual;
    s.recordingFps = rec.running ? rec.fps : 0.0;
    s.recordingDroppedFrames = rec.droppedFrames;
    s.recordingEncoderLag = rec.encoderLagFrames;
    s.recordingEncodeMs = rec.encodeMs;
    s.recordingWriteMs = rec.writeMs;
    s.recordingEncoder = rec.encoder.isEmpty() ? m_recordingEncoder : rec.encoder;
    s.recordingError = m_recordingError;
    s.recordingVideoKbps = rec.videoKbps;
    s.streamingTargetFps = m_settings.streamingVideo.fps;
    s.streamingFps = stream.running ? stream.fps : m_streamFps;
    s.streamingDroppedFrames = m_streamDropped;
    s.streamingEncoderLag = m_streamEncoderLag;
    s.streamingNetworkDroppedFrames = m_streamNetworkDropped;
    s.streamingCaptureDroppedFrames = m_streamCaptureDropped;
    s.streamingEncodeMs = m_streamEncodeMs;
    s.networkStability = m_streamStability;
    s.uploadKbps = m_streamUploadKbps;
    s.streamingTargetKbps = m_streamTargetKbps > 0 ? m_streamTargetKbps : m_settings.streamingVideo.bitrateKbps;
    s.streamingError = m_streamError;
    s.captureRunning = m_capture.running();
    s.captureFps = m_capture.capturedFps();
    s.captureLatencyMs = m_capture.captureLatencyMs();
    s.captureDroppedFrames = 0;
    s.audioRunning = m_audio.running();
    s.audioChannels = m_audio.capturedChannelCount();
    s.audioError = audioWarning();
    s.diskWritable = QFileInfo(m_settings.recordingsDir).isWritable()
                     || QFileInfo(QFileInfo(m_settings.recordingsDir).absolutePath()).isWritable();
    s.diskFreeBytes = diskFreeBytes();
    const VrStatus &vr = m_vrManager.status();
    s.vrActive = m_vrManager.vrActive()
                 && (m_settings.recordingSource.kind == CaptureKind::VrMirror || m_settings.vr.enabled);
    s.vrDroppedFrames = std::max(rec.droppedFrames, stream.captureDroppedFrames);
    QVariantMap vrp = vrPerformanceMap();
    const QVariantMap appFps = vrp.value(QStringLiteral("vr_application_fps")).toMap();
    if (appFps.value(QStringLiteral("available")).toBool())
        s.vrFps = appFps.value(QStringLiteral("value")).toDouble();
    if (s.vrActive) {
        if (m_settings.recordingSource.kind == CaptureKind::VrMirror && !m_capture.running())
            s.vrWarnings << QStringLiteral("VR mirror capture is selected but the capture pipeline is not running.");
        if (s.vrDroppedFrames > 0)
            s.vrWarnings << QStringLiteral("VR capture dropped %1 frame(s).").arg(s.vrDroppedFrames);
        if (s.captureFps > 0 && s.recording && s.recordingTargetFps > 0
            && s.captureFps < s.recordingTargetFps * 0.85)
            s.vrWarnings << QStringLiteral("VR capture FPS is below the recording target.");
    }
    return s;
}

QVariantList AppController::performanceRecommendations() const
{
    QVariantList list;
    const PerformanceSnapshot s = performanceSnapshot();
    for (const PerformanceRecommendation &r : buildPerformanceRecommendations(s)) {
        QVariantMap m;
        m[QStringLiteral("code")] = r.code;
        m[QStringLiteral("severity")] = r.severity;
        m[QStringLiteral("category")] = r.category;
        m[QStringLiteral("title")] = r.title;
        m[QStringLiteral("message")] = r.message;
        m[QStringLiteral("suggestion")] = r.suggestion;
        list.append(m);
    }
    return list;
}

QVariantMap AppController::performanceStatusMap() const
{
    const PerformanceSnapshot s = performanceSnapshot();
    const MediaSession::Stats rec = recordingStats();
    const MediaSession::Stats stream = streamStats();
    QVariantMap m;
    m[QStringLiteral("timestamp")] = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    m[QStringLiteral("cpu")] = QVariantMap{
        {QStringLiteral("percent"), s.cpuPercent},
        {QStringLiteral("usage_percent"), s.cpuPercent},
        {QStringLiteral("source"), QStringLiteral("/proc/stat")}};
    m[QStringLiteral("memory")] = QVariantMap{
        {QStringLiteral("percent"), s.memoryPercent},
        {QStringLiteral("usage_percent"), s.memoryPercent},
        {QStringLiteral("used_mb"), s.memoryUsedMb},
        {QStringLiteral("total_mb"), s.memoryTotalMb},
        {QStringLiteral("available_mb"), std::max(0, s.memoryTotalMb - s.memoryUsedMb)}};
    m[QStringLiteral("gpu")] = QVariantMap{
        {QStringLiteral("available"), s.gpuAvailable},
        {QStringLiteral("vendor"), gpuVendor(m_caps, m_monitor.gpu())},
        {QStringLiteral("model"), m_caps.gpuName.isEmpty() ? m_monitor.gpuName() : m_caps.gpuName},
        {QStringLiteral("percent"), s.gpuPercent},
        {QStringLiteral("utilization_percent"), s.gpuPercent},
        {QStringLiteral("encoder_percent"), s.gpuEncoderPercent},
        {QStringLiteral("vram_used_mb"), s.gpuMemoryUsedMb},
        {QStringLiteral("vram_total_mb"), s.gpuMemoryTotalMb},
        {QStringLiteral("temperature_c"), s.gpuTempC},
        {QStringLiteral("source"), m_monitor.gpu().source},
        {QStringLiteral("note"), s.gpuAvailable ? QString()
                                                : QStringLiteral("GPU telemetry is unavailable on this driver/vendor. CPU, memory and encoder statistics are still real measurements.")}};
    const double recFps = s.recordingFps > 0.0 ? s.recordingFps
        : (m_recordingFps.toDouble() > 0.0 ? m_recordingFps.toDouble() : 0.0);
    m[QStringLiteral("recording")] = QVariantMap{
        {QStringLiteral("active"), isRecording()},
        {QStringLiteral("fps"), rec.running ? rec.fps : recFps},
        {QStringLiteral("target_fps"), s.recordingTargetFps},
        {QStringLiteral("dropped_frames"), s.recordingDroppedFrames},
        {QStringLiteral("encoder_lag_frames"), s.recordingEncoderLag},
        {QStringLiteral("encode_ms"), s.recordingEncodeMs},
        {QStringLiteral("write_ms"), s.recordingWriteMs},
        {QStringLiteral("encoder"), s.recordingEncoder},
        {QStringLiteral("bitrate_kbps"), s.recordingVideoKbps},
        {QStringLiteral("disk_write_kbps"), m_recordingDiskWriteKbps},
        {QStringLiteral("error"), s.recordingError}};
    m[QStringLiteral("streaming")] = QVariantMap{
        {QStringLiteral("active"), isStreaming()},
        {QStringLiteral("reconnecting"), m_streamReconnecting},
        {QStringLiteral("fps"), s.streamingFps},
        {QStringLiteral("target_fps"), s.streamingTargetFps},
        {QStringLiteral("dropped_frames"), s.streamingDroppedFrames},
        {QStringLiteral("encoder_lag_frames"), s.streamingEncoderLag},
        {QStringLiteral("network_dropped_frames"), s.streamingNetworkDroppedFrames},
        {QStringLiteral("capture_dropped_frames"), s.streamingCaptureDroppedFrames},
        {QStringLiteral("encoder_dropped_frames"), m_streamEncoderDropped},
        {QStringLiteral("encode_ms"), s.streamingEncodeMs},
        {QStringLiteral("network_stability"), s.networkStability},
        {QStringLiteral("upload_kbps"), s.uploadKbps},
        {QStringLiteral("target_kbps"), s.streamingTargetKbps},
        {QStringLiteral("error"), s.streamingError},
        {QStringLiteral("state"), m_streamState}};
    m[QStringLiteral("capture")] = QVariantMap{
        {QStringLiteral("running"), s.captureRunning},
        {QStringLiteral("fps"), s.captureFps},
        {QStringLiteral("latency_ms"), s.captureLatencyMs},
        {QStringLiteral("frames_captured"), double(m_capture.framesCaptured())}};
    const int recBufferFrames = m_audio.available(AudioProfileKind::Recording, 0);
    const int streamBufferFrames = m_audio.available(AudioProfileKind::Streaming, 0);
    auto bufferMs = [](int frames) { return int(std::llround(frames * 1000.0 / AudioEngine::kSampleRate)); };
    m[QStringLiteral("audio")] = QVariantMap{
        {QStringLiteral("running"), s.audioRunning},
        {QStringLiteral("channels"), s.audioChannels},
        {QStringLiteral("warning"), s.audioError},
        {QStringLiteral("buffering"), QStringLiteral("bounded lock-free rings per source; track timestamps follow the wall clock")},
        {QStringLiteral("recording_buffer_frames"), recBufferFrames},
        {QStringLiteral("streaming_buffer_frames"), streamBufferFrames},
        {QStringLiteral("recording_buffer_ms"), bufferMs(recBufferFrames)},
        {QStringLiteral("streaming_buffer_ms"), bufferMs(streamBufferFrames)},
        {QStringLiteral("track_buffer_capacity_ms"), 2000}};
    m[QStringLiteral("disk")] = QVariantMap{
        {QStringLiteral("writable"), s.diskWritable},
        {QStringLiteral("free_bytes"), double(s.diskFreeBytes)},
        {QStringLiteral("free_text"), diskFreeText()},
        {QStringLiteral("total_text"), diskTotalText()},
        {QStringLiteral("warning"), storageWarning()},
        {QStringLiteral("write_kbps"), m_recordingDiskWriteKbps},
        {QStringLiteral("remaining_seconds"), recordingRemainingSeconds()}};
    m[QStringLiteral("network")] = QVariantMap{
        {QStringLiteral("streaming"), isStreaming()},
        {QStringLiteral("reconnecting"), m_streamReconnecting},
        {QStringLiteral("upload_kbps"), s.uploadKbps},
        {QStringLiteral("target_kbps"), s.streamingTargetKbps},
        {QStringLiteral("stability_percent"), s.networkStability},
        {QStringLiteral("dropped_frames"), s.streamingNetworkDroppedFrames}};
    m[QStringLiteral("encoder")] = QVariantMap{
        {QStringLiteral("recording_encoder"), s.recordingEncoder},
        {QStringLiteral("encode_ms"), std::max(s.recordingEncodeMs, s.streamingEncodeMs)},
        {QStringLiteral("encoder_lag_frames"), std::max(s.recordingEncoderLag, s.streamingEncoderLag)},
        {QStringLiteral("gpu_encoder_percent"), s.gpuEncoderPercent},
        {QStringLiteral("utilization_available"), s.gpuEncoderPercent >= 0},
        {QStringLiteral("selected_for_h264"), m_caps.encoderLabel(Codec::H264)},
        {QStringLiteral("selected_for_hevc"), m_caps.encoderLabel(Codec::HEVC)}};
    m[QStringLiteral("vr")] = vrPerformanceMap();
    m[QStringLiteral("vr_active")] = s.vrActive;
    m[QStringLiteral("recommendations")] = performanceRecommendations();
    m[QStringLiteral("optimization")] = optimizationSettingsMap();
    QVariantMap outputs;
    outputs[QStringLiteral("recording")] = isRecording();
    outputs[QStringLiteral("streaming")] = isStreaming();
    outputs[QStringLiteral("stream_reconnecting")] = m_streamReconnecting;
    m[QStringLiteral("outputs")] = outputs;
    return m;
}

QVariantMap AppController::performanceAnalysisMap() const
{
    const PerformanceSnapshot s = performanceSnapshot();
    const QVariantList recs = performanceRecommendations();
    QVariantMap m;
    m[QStringLiteral("status")] = performanceStatusMap();
    m[QStringLiteral("recommendations")] = recs;
    m[QStringLiteral("problem_count")] = recs.size();
    m[QStringLiteral("healthy")] = recs.isEmpty();
    QVariantMap assessment = outputAssessment();
    m[QStringLiteral("can_record_and_stream")] = assessment.value(QStringLiteral("can_record_and_stream"),
                                                                 assessment.value(QStringLiteral("simultaneous")));
    m[QStringLiteral("output_assessment")] = assessment;
    m[QStringLiteral("analysis")] = [&]() {
        QStringList lines;
        if (recs.isEmpty()) {
            lines << (isRecording() || isStreaming()
                          ? QStringLiteral("No immediate performance problem is detected for the active output(s).")
                          : QStringLiteral("No immediate performance problem is detected. Start a recording or benchmark to measure under load."));
        } else {
            for (const QVariant &v : recs) {
                const QVariantMap r = v.toMap();
                lines << QStringLiteral("%1: %2").arg(r.value(QStringLiteral("title")).toString(),
                                                       r.value(QStringLiteral("message")).toString());
            }
        }
        if (s.gpuAvailable) {
            lines << QStringLiteral("GPU telemetry: %1% GPU, %2% encoder, %3/%4 MB VRAM.")
                         .arg(s.gpuPercent).arg(s.gpuEncoderPercent)
                         .arg(s.gpuMemoryUsedMb).arg(s.gpuMemoryTotalMb);
        } else {
            lines << QStringLiteral("GPU telemetry is unavailable; no GPU utilization claim is made.");
        }
        lines << QStringLiteral("Hardware encoder: %1; software fallback: x264=%2, x265=%3.")
                     .arg((m_caps.nvencH264 || m_caps.nvencHevc) ? QStringLiteral("NVENC available") : QStringLiteral("not available"))
                     .arg(m_caps.x264 ? QStringLiteral("available") : QStringLiteral("missing"))
                     .arg(m_caps.x265 ? QStringLiteral("available") : QStringLiteral("missing"));
        lines << QStringLiteral("VAAPI is probe-only; AMD AMF and Intel QSV are not implemented.");
        return lines;
    }();
    QVariantMap comparison;
    comparison[QStringLiteral("hardware_encoders")] = QStringList{
        m_caps.nvencH264 ? QStringLiteral("NVENC H.264") : QString(),
        m_caps.nvencHevc ? QStringLiteral("NVENC HEVC") : QString()}.filter(QRegularExpression(QStringLiteral(".")));
    comparison[QStringLiteral("software_encoders")] = QStringList{
        m_caps.x264 ? QStringLiteral("CPU x264") : QString(),
        m_caps.x265 ? QStringLiteral("CPU x265") : QString()}.filter(QRegularExpression(QStringLiteral(".")));
    comparison[QStringLiteral("note")] = QStringLiteral("For an exact HEVC versus H.264 comparison on this machine, run the encoder benchmark with codec h264 and again with codec hevc; both results are stored and compared below.");
    comparison[QStringLiteral("recent_results")] = benchmarkResults();
    comparison[QStringLiteral("comparison")] = benchmarkComparisonJson();
    m[QStringLiteral("encoder_comparison")] = comparison;
    QVariantMap opt;
    opt[QStringLiteral("enabled")] = m_settings.optimization.automatic;
    opt[QStringLiteral("settings")] = optimizationSettingsMap();
    opt[QStringLiteral("history")] = QVariantList(m_optimizationLog.cbegin(), m_optimizationLog.cend());
    opt[QStringLiteral("note")] = QStringLiteral("Automatic optimization never changes game graphics settings or the VR runtime. Recording changes take effect at the next start; only streaming bitrate can change live.");
    m[QStringLiteral("auto_optimization")] = opt;
    return m;
}

QVariantMap AppController::optimizationSettingsMap() const
{
    const OptimizationSettings &o = m_settings.optimization;
    QVariantMap m;
    m[QStringLiteral("automatic")] = o.automatic;
    m[QStringLiteral("allow_bitrate_reduction")] = o.allowBitrateReduction;
    m[QStringLiteral("allow_fps_reduction")] = o.allowFpsReduction;
    m[QStringLiteral("allow_resolution_reduction")] = o.allowResolutionReduction;
    m[QStringLiteral("cooldown_seconds")] = o.cooldownSeconds;
    m[QStringLiteral("last_applied_at_ms")] = double(m_lastOptimizationMs);
    m[QStringLiteral("history")] = QVariantList(m_optimizationLog.cbegin(), m_optimizationLog.cend());
    m[QStringLiteral("safe_scope")] = QStringList{
        QStringLiteral("streaming bitrate (live, via the existing adaptive restart)"),
        QStringLiteral("recording bitrate for the next start"),
        QStringLiteral("recording FPS for the next start"),
        QStringLiteral("recording resolution for the next start")};
    m[QStringLiteral("never_changes")] = QStringList{
        QStringLiteral("game graphics settings"),
        QStringLiteral("VR runtime / WiVRn / OpenXR settings"),
        QStringLiteral("active recording video settings"),
        QStringLiteral("stream keys or destinations")};
    return m;
}

bool AppController::setOptimizationSettingsMap(const QVariantMap &patch, QString *error)
{
    AppSettings next = m_settings;
    OptimizationSettings &o = next.optimization;
    auto readBool = [&](const QString &key, bool &target, bool &ok) {
        if (!patch.contains(key))
            return;
        const QVariant v = patch.value(key);
        if (v.typeId() != QMetaType::Bool) {
            if (error) *error = QStringLiteral("%1 must be a boolean.").arg(key);
            ok = false;
            return;
        }
        target = v.toBool();
    };
    bool ok = true;
    readBool(QStringLiteral("automatic"), o.automatic, ok);
    readBool(QStringLiteral("enabled"), o.automatic, ok);
    readBool(QStringLiteral("allow_bitrate_reduction"), o.allowBitrateReduction, ok);
    readBool(QStringLiteral("allow_fps_reduction"), o.allowFpsReduction, ok);
    readBool(QStringLiteral("allow_resolution_reduction"), o.allowResolutionReduction, ok);
    if (!ok)
        return false;
    if (patch.contains(QStringLiteral("cooldown_seconds"))) {
        const QVariant v = patch.value(QStringLiteral("cooldown_seconds"));
        bool converted = false;
        const int sec = v.toInt(&converted);
        if (!converted || sec < 5 || sec > 600) {
            if (error) *error = QStringLiteral("cooldown_seconds must be an integer between 5 and 600.");
            return false;
        }
        o.cooldownSeconds = sec;
    }
    applySettings(next);
    emit optimizationChanged();
    return true;
}

void AppController::runAutoOptimization()
{
    if (!m_settings.optimization.automatic)
        return;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const qint64 cooldownMs = qint64(std::max(5, m_settings.optimization.cooldownSeconds)) * 1000;
    if (m_lastOptimizationMs > 0 && now - m_lastOptimizationMs < cooldownMs)
        return;
    const PerformanceSnapshot s = performanceSnapshot();
    const OptimizationDecision d = chooseAutoOptimization(s, m_settings.optimization);
    if (!d.apply)
        return;
    QVariantMap entry;
    entry[QStringLiteral("timestamp")] = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    entry[QStringLiteral("kind")] = d.kind;
    entry[QStringLiteral("reason")] = d.reason;
    entry[QStringLiteral("verified")] = false;
    m_lastOptimizationMs = now;
    if (d.kind == QStringLiteral("stream_bitrate_live")) {
        if (!isStreaming()) {
            entry[QStringLiteral("message")] = QStringLiteral("Streaming is not active; live bitrate adjustment was not applied.");
            entry[QStringLiteral("result")] = QStringLiteral("skipped");
        } else {
            const int before = m_streamTargetKbps;
            applyAutoBitrate(d.intValue, QStringLiteral("Safe auto optimization: %1").arg(d.reason));
            const bool accepted = m_streamAutoTargetKbps == d.intValue
                                  && (m_streamBitrateRestart || m_streamTargetKbps == d.intValue
                                      || m_streamReconnectTimer.isActive());
            entry[QStringLiteral("message")] = QStringLiteral("Requested streaming bitrate change from %1 to %2 kbit/s via the existing adaptive bitrate restart. Verified target accepted=%3; the new session target is %4 kbit/s.")
                                                   .arg(before).arg(d.intValue)
                                                   .arg(accepted ? QStringLiteral("yes") : QStringLiteral("no"))
                                                   .arg(m_streamAutoTargetKbps);
            entry[QStringLiteral("verified")] = accepted;
            entry[QStringLiteral("result")] = accepted ? QStringLiteral("applied_live") : QStringLiteral("not_verified");
            entry[QStringLiteral("before")] = before;
            entry[QStringLiteral("after")] = m_streamAutoTargetKbps;
        }
    } else if (d.kind == QStringLiteral("recording_bitrate")
               || d.kind == QStringLiteral("recording_fps")
               || d.kind == QStringLiteral("recording_resolution")) {
        AppSettings next = m_settings;
        if (vrModeActive() && next.vr.video.width == s.recordingWidth
            && next.vr.video.height == s.recordingHeight && next.vr.video.fps == s.recordingFpsSetting) {
            entry[QStringLiteral("message")] = QStringLiteral("VR recording is active; automatic recording changes are skipped so the VR runtime/session is never disturbed.");
            entry[QStringLiteral("result")] = QStringLiteral("skipped_vr");
        } else {
            bool changed = false;
            if (d.kind == QStringLiteral("recording_bitrate")) {
                const int target = std::clamp(d.intValue, 500, 200000);
                if (next.recordingVideo.bitrateKbps != target) {
                    next.recordingVideo.bitrateKbps = target;
                    changed = true;
                }
                entry[QStringLiteral("before")] = s.recordingBitrateKbps;
                entry[QStringLiteral("after")] = next.recordingVideo.bitrateKbps;
            } else if (d.kind == QStringLiteral("recording_fps")) {
                const int target = std::clamp(d.intValue, 1, 240);
                if (next.recordingVideo.fps != target) {
                    next.recordingVideo.fps = target;
                    changed = true;
                }
                entry[QStringLiteral("before")] = s.recordingFpsSetting;
                entry[QStringLiteral("after")] = next.recordingVideo.fps;
            } else if (d.kind == QStringLiteral("recording_resolution")) {
                const int targetW = d.intValue / 100000;
                const int targetH = d.intValue % 100000;
                if (next.recordingVideo.width != targetW || next.recordingVideo.height != targetH) {
                    next.recordingVideo.width = targetW;
                    next.recordingVideo.height = targetH;
                    changed = true;
                }
                entry[QStringLiteral("before")] = QStringLiteral("%1x%2").arg(s.recordingWidth).arg(s.recordingHeight);
                entry[QStringLiteral("after")] = QStringLiteral("%1x%2").arg(next.recordingVideo.width).arg(next.recordingVideo.height);
            }
            if (changed) {
                entry[QStringLiteral("message")] = QStringLiteral("%1. Applied to the saved recording settings for the next start; the active recording is not interrupted. This can be undone in Settings or Profiles.")
                                                       .arg(d.reason);
                entry[QStringLiteral("result")] = QStringLiteral("applied_next_start");
                applySettings(next);
                bool verified = false;
                if (d.kind == QStringLiteral("recording_bitrate"))
                    verified = m_settings.recordingVideo.bitrateKbps == std::clamp(d.intValue, 500, 200000);
                else if (d.kind == QStringLiteral("recording_fps"))
                    verified = m_settings.recordingVideo.fps == std::clamp(d.intValue, 1, 240);
                else {
                    verified = m_settings.recordingVideo.width == d.intValue / 100000
                               && m_settings.recordingVideo.height == d.intValue % 100000;
                }
                entry[QStringLiteral("verified")] = verified;
                entry[QStringLiteral("message")] = entry.value(QStringLiteral("message")).toString()
                    + (verified ? QStringLiteral(" Verified in saved settings.")
                                : QStringLiteral(" Verification failed: settings did not retain the change."));
            } else {
                entry[QStringLiteral("message")] = QStringLiteral("No recording setting change was needed or it was already applied.");
                entry[QStringLiteral("result")] = QStringLiteral("unchanged");
            }
        }
    }
    m_optimizationLog.append(entry);
    while (m_optimizationLog.size() > 20)
        m_optimizationLog.removeFirst();
    emit optimizationChanged();
    emit statsChanged();
}

QVariantMap AppController::runBenchmark(const QString &kindIn, double secondsIn,
                                        const QVariantMap &options, QString *error)
{
    const QString kind = kindIn.trimmed().toLower();
    if (kind != QStringLiteral("encoder") && kind != QStringLiteral("capture")
        && kind != QStringLiteral("output") && kind != QStringLiteral("simultaneous")) {
        if (error) *error = QStringLiteral("Benchmark kind must be encoder, capture, output or simultaneous.");
        return {};
    }
    if (isRecording() || isStreaming() || m_pendingRecord || m_pendingStream || isBusy()) {
        if (error) *error = QStringLiteral("Stop recording and streaming before running a benchmark.");
        return {};
    }
    if (!m_benchmarkRunning.isEmpty()) {
        if (error) *error = QStringLiteral("A benchmark is already running: %1").arg(m_benchmarkRunning);
        return {};
    }
    if (!m_capsReady) {
        if (error) *error = QStringLiteral("Hardware capability detection is still running. Try again in a moment.");
        return {};
    }
    const double seconds = std::clamp(secondsIn <= 0.0 ? 2.0 : secondsIn, 0.5, 15.0);
    VideoSettings v;
    QString parseError;
    if (!parseBenchmarkVideo(options, m_settings, m_caps, &v, &parseError)) {
        if (error) *error = parseError;
        return {};
    }
    m_benchmarkRunning = kind;
    m_benchmarkError.clear();
    emit benchmarksChanged();

    BenchmarkResult result;
    result.id = QUuid::createUuid().toString(QUuid::WithoutBraces).left(12);
    result.kind = kind;
    result.timestamp = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    result.width = v.width;
    result.height = v.height;
    result.fps = v.fps;
    result.codec = codecName(v.codec);
    result.configSummary = QStringLiteral("%1x%2 @ %3 FPS · %4 · %5 · %6 %7 kbit/s")
                               .arg(v.width).arg(v.height).arg(v.fps).arg(codecName(v.codec),
                                   bitrateModeName(v.mode), qualityName(v.quality)).arg(v.bitrateKbps);
    result.label = options.value(QStringLiteral("label")).toString().trimmed();
    if (result.label.isEmpty()) {
        result.label = QStringLiteral("%1 %2x%3 @ %4 FPS %5")
                           .arg(kind.left(1).toUpper() + kind.mid(1))
                           .arg(v.width).arg(v.height).arg(v.fps).arg(codecName(v.codec));
    }
    if (kind == QStringLiteral("simultaneous"))
        result.label += QStringLiteral(" + localhost stream");
    QString failure;
    auto finish = [&]() -> QVariantMap {
        m_benchmarkRunning.clear();
        if (result.averageFps <= 0.0 && result.errors.isEmpty())
            result.errors << QStringLiteral("No frames were encoded or captured during the benchmark.");
        if (!failure.isEmpty() && result.errors.isEmpty())
            result.errors << failure;
        AppSettings next = m_settings;
        next.benchmarkResults.append(result);
        while (next.benchmarkResults.size() > 30)
            next.benchmarkResults.removeFirst();
        applySettings(next);
        emit benchmarksChanged();
        if (!failure.isEmpty() || result.errors.isEmpty() == false) {
            if (error) *error = result.errors.join(QStringLiteral("; "));
        }
        return benchmarkToMap(result);
    };

    m_monitor.pollNow();
    if (kind == QStringLiteral("encoder")) {
        VideoEncoder enc;
        QString openError;
        if (!enc.open(v, m_caps, &openError)) {
            failure = QStringLiteral("Encoder initialization failed: %1").arg(openError);
            return finish();
        }
        result.encoder = enc.info().encoder;
        if (v.encoder == EncoderPreference::Hardware && !enc.info().hardware)
            result.errors << QStringLiteral("Hardware encoder was requested but the encoder initialized a software path.");
        if (v.encoder == EncoderPreference::Auto && m_caps.hardwareAvailable(v.codec) && !enc.info().hardware)
            result.errors << QStringLiteral("Hardware encoder was available but failed to open; software fallback was used.");
        VideoFrame frame = makePatternFrame(v.width, v.height);
        const int totalFrames = std::max(12, int(std::lround(v.fps * seconds)));
        QElapsedTimer timer;
        timer.start();
        qint64 totalBytes = 0;
        for (int i = 0; i < totalFrames; ++i) {
            frame.sequence = quint64(i);
            frame.ptsNs = int64_t(i) * 1000000000LL / std::max(1, v.fps);
            std::vector<AVPacket *> packets;
            QString encError;
            if (!enc.encode(frame, frame.ptsNs / 1000, packets, &encError)) {
                result.errors << encError;
                for (AVPacket *p : packets) av_packet_free(&p);
                break;
            }
            for (AVPacket *p : packets) {
                totalBytes += p->size;
                av_packet_free(&p);
            }
        }
        std::vector<AVPacket *> flushed;
        enc.flush(flushed);
        for (AVPacket *p : flushed) {
            totalBytes += p->size;
            av_packet_free(&p);
        }
        const double elapsed = timer.elapsed() / 1000.0;
        result.durationSeconds = elapsed;
        if (elapsed > 0.0) {
            result.averageFps = double(totalFrames) / elapsed;
            result.recordingKbps = double(totalBytes) * 8.0 / elapsed / 1000.0;
        }
        result.minimumFps = 0.0;
        result.fileSizeBytes = totalBytes;
        enc.close();
    } else if (kind == QStringLiteral("capture")) {
        CaptureEngine capture;
        QString captureError;
        QObject::connect(&capture, &CaptureEngine::failed, [&](const QString &msg) { captureError = msg; });
        SourceSettings src;
        src.kind = CaptureKind::TestPattern;
        src.label = QStringLiteral("Benchmark test pattern");
        if (!capture.start(src, v.width, v.height, v.fps)) {
            failure = QStringLiteral("Capture test pattern did not start: %1").arg(captureError);
            return finish();
        }
        QElapsedTimer waitTimer;
        waitTimer.start();
        while (!capture.running() && waitTimer.elapsed() < 5000 && captureError.isEmpty())
            pumpEvents(10);
        if (!capture.running()) {
            failure = captureError.isEmpty() ? QStringLiteral("Capture test pattern did not become ready.")
                                             : QStringLiteral("Capture failed: %1").arg(captureError);
            capture.stop();
            return finish();
        }
        result.encoder = QStringLiteral("Test pattern (no encoder)");
        QElapsedTimer timer;
        timer.start();
        quint64 lastFrames = capture.framesCaptured();
        qint64 lastSampleMs = 0;
        double minFps = 0.0;
        bool haveMin = false;
        while (timer.elapsed() < qint64(seconds * 1000.0)) {
            pumpEvents(100);
            const qint64 nowMs = timer.elapsed();
            if (nowMs - lastSampleMs >= 200) {
                const quint64 frames = capture.framesCaptured();
                const double sampleFps = double(frames - lastFrames) * 1000.0 / double(std::max<qint64>(1, nowMs - lastSampleMs));
                if (sampleFps > 0.0) {
                    minFps = haveMin ? std::min(minFps, sampleFps) : sampleFps;
                    haveMin = true;
                }
                lastFrames = frames;
                lastSampleMs = nowMs;
            }
        }
        const double elapsed = timer.elapsed() / 1000.0;
        const quint64 frames = capture.framesCaptured();
        if (captureError.isEmpty() == false)
            result.errors << captureError;
        result.durationSeconds = elapsed;
        result.averageFps = elapsed > 0.0 ? double(frames) / elapsed : 0.0;
        result.minimumFps = haveMin ? minFps : 0.0;
        result.droppedFrames = std::max(0, int(std::llround(seconds * v.fps - double(frames))));
        result.fileSizeBytes = 0;
        capture.stop();
    } else {
        // output or simultaneous: real CaptureEngine test pattern + silent
        // AudioEngine + MediaSession (record, and an independent stream to a
        // localhost only RTMP endpoint for "simultaneous").
        auto rejectInput = [&](const QString &msg) -> QVariantMap {
            m_benchmarkRunning.clear();
            emit benchmarksChanged();
            if (error) *error = msg;
            return {};
        };
        QString streamUrl;
        if (kind == QStringLiteral("simultaneous")) {
            streamUrl = options.value(QStringLiteral("stream_url")).toString().trimmed();
            if (streamUrl.isEmpty()) {
                return rejectInput(QStringLiteral("simultaneous benchmark needs stream_url pointing to a local test server, for example rtmp://127.0.0.1:1935/live. Public streaming servers are rejected."));
            }
            const QUrl u(streamUrl);
            const QString host = u.host().toLower();
            if (u.scheme() != QStringLiteral("rtmp") && u.scheme() != QStringLiteral("rtmps")) {
                return rejectInput(QStringLiteral("stream_url must be an rtmp:// or rtmps:// URL."));
            }
            if (host != QStringLiteral("localhost") && host != QStringLiteral("127.0.0.1")
                && host != QStringLiteral("::1")) {
                return rejectInput(QStringLiteral("Benchmark streaming is only allowed to localhost/127.0.0.1/::1. Public or remote stream servers are never contacted by a benchmark."));
            }
        }
        const AudioProfile silent = silentAudioProfile();
        AudioEngine audio;
        audio.start();
        audio.setProfiles(silent, silent);
        CaptureEngine capture;
        QString captureError;
        QObject::connect(&capture, &CaptureEngine::failed, [&](const QString &msg) { captureError = msg; });
        SourceSettings src;
        src.kind = CaptureKind::TestPattern;
        src.label = QStringLiteral("Benchmark test pattern");
        int capW = v.width, capH = v.height, capFps = v.fps;
        VideoSettings sv;
        const bool simultaneous = kind == QStringLiteral("simultaneous");
        if (simultaneous) {
            sv = v;
            sv.width = options.value(QStringLiteral("stream_width"), 1920).toInt();
            sv.height = options.value(QStringLiteral("stream_height"), 1080).toInt();
            sv.fps = options.value(QStringLiteral("stream_fps"), std::min(60, v.fps)).toInt();
            sv.bitrateKbps = options.value(QStringLiteral("stream_bitrate_kbps"), 4000).toInt();
            sv.codec = Codec::H264;
            sv.encoder = v.encoder;
            sv.mode = BitrateMode::Cbr;
            sv.quality = QualityPreset::Balanced;
            if (sv.width < 16 || sv.height < 16 || sv.width % 2 || sv.height % 2 || sv.fps < 1 || sv.fps > 240
                || sv.bitrateKbps < 100) {
                audio.stop();
                return rejectInput(QStringLiteral("Invalid stream benchmark dimensions/FPS/bitrate."));
            }
            capW = std::max(v.width, sv.width);
            capH = std::max(v.height, sv.height);
            capFps = std::max(v.fps, sv.fps);
        }
        if (!capture.start(src, capW, capH, capFps)) {
            failure = QStringLiteral("Capture test pattern did not start: %1").arg(captureError);
            audio.stop();
            return finish();
        }
        QElapsedTimer waitTimer;
        waitTimer.start();
        while (!capture.running() && waitTimer.elapsed() < 5000 && captureError.isEmpty())
            pumpEvents(10);
        if (!capture.running()) {
            failure = captureError.isEmpty() ? QStringLiteral("Capture test pattern did not become ready.")
                                             : QStringLiteral("Capture failed: %1").arg(captureError);
            capture.stop();
            audio.stop();
            return finish();
        }
        const QString baseDir = QDir::tempPath() + QStringLiteral("/nebula-bench-%1-%2")
                                                       .arg(QCoreApplication::applicationPid())
                                                       .arg(result.id);
        QDir().mkpath(baseDir);
        AppSettings settings = m_settings;
        settings.recordingsDir = baseDir;
        settings.container = QStringLiteral("mkv");
        settings.remuxToMp4 = false;
        settings.recordingVideo = v;
        settings.recordingVideo.maxFileSizeMb = 0;
        settings.recordingAudio = silent;
        settings.streamingAudio = silent;
        settings.streamingVideo = simultaneous ? sv : v;
        if (simultaneous) {
            settings.stream.provider = StreamProvider::Custom;
            settings.stream.serverUrl = streamUrl;
            settings.stream.streamKey = options.value(QStringLiteral("stream_key"),
                                                      QStringLiteral("benchmark-local")).toString();
            if (settings.stream.streamKey.trimmed().isEmpty())
                settings.stream.streamKey = QStringLiteral("benchmark-local");
            settings.stream.destinations.clear();
            settings.stream.activeDestinationId.clear();
            settings.stream.autoReconnect = false;
            settings.stream.previewEnabled = false;
        }
        MediaSession recorder(MediaSession::Mode::Record, &capture, &audio);
        QString recError;
        if (!recorder.start(settings, &recError)) {
            failure = QStringLiteral("Recording benchmark did not start: %1").arg(recError);
            capture.stop();
            audio.stop();
            QDir(baseDir).removeRecursively();
            return finish();
        }
        std::unique_ptr<MediaSession> streamer;
        if (simultaneous) {
            streamer = std::make_unique<MediaSession>(MediaSession::Mode::Stream, &capture, &audio);
            QString streamError;
            const QString url = MediaSession::streamUrl(settings.stream, &streamError);
            if (url.isEmpty() || !streamer->start(settings, &streamError)) {
                failure = QStringLiteral("Simultaneous streaming benchmark did not start: %1").arg(streamError);
                recorder.stop();
                capture.stop();
                audio.stop();
                QDir(baseDir).removeRecursively();
                return finish();
            }
        }
        result.encoder = recorder.stats().encoder;
        QElapsedTimer timer;
        timer.start();
        qint64 lastSampleMs = 0;
        double minFps = 0.0;
        bool haveMin = false;
        while (timer.elapsed() < qint64(seconds * 1000.0)) {
            pumpEvents(100);
            const MediaSession::Stats st = recorder.stats();
            const qint64 nowMs = timer.elapsed();
            if (nowMs - lastSampleMs >= 300 && st.fps > 0.0) {
                minFps = haveMin ? std::min(minFps, st.fps) : st.fps;
                haveMin = true;
                lastSampleMs = nowMs;
            }
            if (!recorder.isRunning()) {
                if (!st.error.isEmpty())
                    result.errors << st.error;
                break;
            }
            if (streamer && !streamer->isRunning()) {
                const MediaSession::Stats ss = streamer->stats();
                if (!ss.error.isEmpty())
                    result.errors << QStringLiteral("Stream: %1").arg(ss.error);
            }
        }
        const qint64 elapsedMs = timer.elapsed();
        const MediaSession::Stats rec = recorder.stats();
        const MediaSession::Stats str = streamer ? streamer->stats() : MediaSession::Stats{};
        recorder.stop();
        if (streamer)
            streamer->stop();
        capture.stop();
        audio.stop();
        const double elapsed = elapsedMs / 1000.0;
        result.durationSeconds = elapsed;
        result.averageFps = elapsed > 0.0 ? double(rec.encodedFrames) / elapsed : 0.0;
        result.minimumFps = haveMin ? minFps : 0.0;
        result.droppedFrames = rec.droppedFrames + (simultaneous ? str.captureDroppedFrames : 0);
        result.encoderLagFrames = std::max(rec.encoderLagFrames, str.encoderLagFrames);
        result.recordingKbps = rec.totalKbps > 0 ? double(rec.totalKbps)
                                                 : (elapsed > 0.0 ? double(rec.bytes) * 8.0 / elapsed / 1000.0 : 0.0);
        result.fileSizeBytes = rec.bytes;
        if (result.encoder.isEmpty())
            result.encoder = rec.encoder;
        if (simultaneous)
            result.configSummary += QStringLiteral(" + stream %1x%2 @ %3 FPS %4 kbit/s to localhost")
                                        .arg(sv.width).arg(sv.height).arg(sv.fps).arg(sv.bitrateKbps);
        const QString path = recorder.outputPath();
        if (!path.isEmpty() && QFileInfo::exists(path)) {
            const MediaInfo info = probeMedia(path);
            if (!info.valid)
                result.errors << QStringLiteral("Probe of the benchmark file failed: %1").arg(info.error);
        } else {
            result.errors << QStringLiteral("The benchmark did not produce a recording file.");
        }
        if (captureError.isEmpty() == false)
            result.errors << captureError;
        if (streamer && !str.error.isEmpty())
            result.errors << QStringLiteral("Stream: %1").arg(str.error);
        QDir(baseDir).removeRecursively();
    }
    m_monitor.pollNow();
    result.cpuPercent = m_monitor.cpuPercent();
    result.gpuPercent = m_monitor.gpuAvailable() ? m_monitor.gpuPercent() : -1;
    result.gpuEncoderPercent = m_monitor.gpuAvailable() ? m_monitor.gpuEncoderPercent() : -1;
    result.gpuMemoryUsedMb = m_monitor.gpuMemoryUsedMb();
    return finish();
}

QVariantList AppController::benchmarkResults() const
{
    QVariantList list;
    const QVector<BenchmarkResult> &results = m_settings.benchmarkResults;
    for (auto it = results.crbegin(); it != results.crend(); ++it) {
        list.append(benchmarkToMap(*it));
    }
    return list;
}

QVariantMap AppController::benchmarkComparisonJson() const
{
    QVariantMap m;
    const QVector<BenchmarkResult> &results = m_settings.benchmarkResults;
    if (results.size() < 2) {
        m[QStringLiteral("available")] = false;
        m[QStringLiteral("note")] = QStringLiteral("Run at least two benchmarks to compare results.");
        return m;
    }
    const BenchmarkResult &a = results.at(results.size() - 2);
    const BenchmarkResult &b = results.last();
    m[QStringLiteral("available")] = true;
    m[QStringLiteral("older")] = benchmarkToMap(a);
    m[QStringLiteral("newer")] = benchmarkToMap(b);
    m[QStringLiteral("delta")] = QVariantMap{
        {QStringLiteral("average_fps"), b.averageFps - a.averageFps},
        {QStringLiteral("minimum_fps"), b.minimumFps - a.minimumFps},
        {QStringLiteral("dropped_frames"), b.droppedFrames - a.droppedFrames},
        {QStringLiteral("encoder_lag_frames"), b.encoderLagFrames - a.encoderLagFrames},
        {QStringLiteral("cpu_percent"), b.cpuPercent - a.cpuPercent},
        {QStringLiteral("gpu_percent"), (b.gpuPercent >= 0 && a.gpuPercent >= 0) ? b.gpuPercent - a.gpuPercent : -1.0},
        {QStringLiteral("gpu_encoder_percent"), (b.gpuEncoderPercent >= 0 && a.gpuEncoderPercent >= 0) ? b.gpuEncoderPercent - a.gpuEncoderPercent : -1.0},
        {QStringLiteral("file_size_bytes"), double(b.fileSizeBytes - a.fileSizeBytes)},
        {QStringLiteral("recording_kbps"), b.recordingKbps - a.recordingKbps}};
    m[QStringLiteral("summary")] = QStringLiteral("Compare %1 (%2) with %3 (%4): average FPS %5, dropped %6, file size %7 bytes.")
                                       .arg(a.label, a.configSummary, b.label, b.configSummary)
                                       .arg(b.averageFps - a.averageFps, 0, 'f', 1)
                                       .arg(b.droppedFrames - a.droppedFrames)
                                       .arg(b.fileSizeBytes - a.fileSizeBytes);
    return m;
}

bool AppController::applyOptimizationPatch(const QVariantMap &patch)
{
    QString error;
    if (!setOptimizationSettingsMap(patch, &error)) {
        showMessage(error, QStringLiteral("error"));
        return false;
    }
    showMessage(m_settings.optimization.automatic
                    ? QStringLiteral("Automatic optimization enabled. Only safe changes are made; game and VR settings are never touched.")
                    : QStringLiteral("Automatic optimization disabled."),
                QStringLiteral("success"));
    return true;
}

QVariantMap AppController::runPerformanceBenchmark(const QString &kind, int seconds)
{
    QString error;
    const QVariantMap result = runBenchmark(kind, double(std::clamp(seconds, 1, 10)), QVariantMap{}, &error);
    if (!error.isEmpty()) {
        showMessage(QStringLiteral("Benchmark: %1").arg(error), result.isEmpty() ? QStringLiteral("error") : QStringLiteral("warning"));
    } else if (!result.isEmpty()) {
        showMessage(QStringLiteral("%1: %2 FPS average, %3 dropped frame(s).")
                        .arg(result.value(QStringLiteral("label")).toString())
                        .arg(result.value(QStringLiteral("average_fps")).toDouble(), 0, 'f', 1)
                        .arg(result.value(QStringLiteral("dropped_frames")).toInt()),
                    QStringLiteral("success"));
    }
    return result;
}

void AppController::clearBenchmarkResults()
{
    AppSettings next = m_settings;
    next.benchmarkResults.clear();
    applySettings(next);
    emit benchmarksChanged();
    showMessage(QStringLiteral("Benchmark results cleared."), QStringLiteral("info"));
}

} // namespace nb
