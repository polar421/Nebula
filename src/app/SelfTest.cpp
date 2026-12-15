// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/SelfTest.h"

#include "audio/AudioEngine.h"
#include "capture/CaptureEngine.h"
#include "config/BitratePlanner.h"
#include "config/Config.h"
#include "core/Core.h"
#include "encode/HardwareCaps.h"
#include "output/MediaSession.h"
#include "output/Recovery.h"
#include "output/Remux.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QTextStream>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <functional>

namespace nb {
namespace {

void pump(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

bool waitFor(const std::function<bool()> &predicate, int timeoutMs)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        if (predicate())
            return true;
        QThread::msleep(20);
    }
    return predicate();
}

} // namespace

int runCapabilityProbe()
{
    QTextStream out(stdout);
    const HardwareCaps caps = HardwareCaps::detect();
    out << "Nebula capability report\n";
    out << "  GPU:        " << (caps.gpuName.isEmpty() ? QStringLiteral("not detected") : caps.gpuName) << '\n';
    out << "  Driver:     " << caps.driverVersion << '\n';
    out << "  Encoders:   " << caps.summary() << '\n';
    out << "  NVENC H264: " << (caps.nvencH264 ? "yes" : "no") << '\n';
    out << "  NVENC HEVC: " << (caps.nvencHevc ? "yes" : "no") << '\n';
    out << "  HEVC 10bit: " << (caps.nvencHevc10 ? "yes" : "no") << '\n';
    out << "  Note:       " << caps.note << '\n';
    const qint64 memTotal = memoryTotalKb();
    const qint64 memAvailable = memoryAvailableKb();
    out << "  RAM:        " << (memTotal / 1024) << " MB total, "
        << ((memTotal - memAvailable) / 1024) << " MB used\n";

    VideoSettings v;
    v.width = 3840;
    v.height = 2160;
    v.fps = 120;
    v.mode = BitrateMode::Quality;
    const EncoderPlan plan = BitratePlanner::plan(v, caps.hardwareAvailable(v.codec),
                                                  caps.tenBitAvailable(v.codec));
    out << "  4K120 plan: " << plan.encoderName << " max " << plan.maxBitrateKbps << " kbit/s\n";
    v.width = 2560;
    v.height = 1440;
    v.fps = 60;
    const SizeEstimate e = BitratePlanner::estimate(v, 192, 2);
    out << "  1440p60 balanced estimate: " << humanBytes(e.bytesPerHour) << " per hour\n";
    return 0;
}

int runSelfTest(const QString &outputDir, int seconds)
{
    QTextStream out(stdout);
    QTextStream err(stderr);
    installLogHandler();
    if (!ensureDir(outputDir)) {
        err << "cannot create " << outputDir << '\n';
        return 2;
    }

    const HardwareCaps caps = HardwareCaps::detect();
    out << "[1/6] encoders: " << caps.summary() << '\n';

    CaptureEngine capture;
    QString captureError;
    QObject::connect(&capture, &CaptureEngine::failed, [&](const QString &m) { captureError = m; });
    SourceSettings source;
    source.kind = CaptureKind::TestPattern;
    source.label = QStringLiteral("Test pattern");
    if (!capture.start(source, 1920, 1080, 60)) {
        err << "capture did not start\n";
        return 3;
    }
    if (!waitFor([&] { return capture.running(); }, 5000)) {
        err << "capture failed: " << captureError << '\n';
        return 3;
    }
    out << "[2/6] capture: " << capture.info() << '\n';

    AudioEngine audio;
    audio.start();
    AudioProfile silent;
    silent.micEnabled = false;
    silent.desktopEnabled = false;
    silent.appsEnabled = false;
    silent.trackCount = 1;
    audio.setProfiles(silent, silent);

    AppSettings settings = AppSettings::defaults();
    settings.recordingsDir = outputDir;
    settings.container = QStringLiteral("mkv");
    settings.recordingVideo.width = 1920;
    settings.recordingVideo.height = 1080;
    settings.recordingVideo.fps = 60;
    settings.recordingVideo.codec = Codec::H264;
    settings.recordingVideo.mode = BitrateMode::Quality;
    settings.recordingVideo.quality = QualityPreset::Balanced;
    settings.recordingAudio = silent;

    MediaSession session(MediaSession::Mode::Record, &capture, &audio);
    QString error;
    if (!session.start(settings, &error)) {
        err << "recording did not start: " << error << '\n';
        return 4;
    }
    out << "[3/6] recording to " << session.outputPath() << '\n';

    for (int i = 0; i < seconds * 10; ++i) {
        pump(100);
        if (!session.isRunning()) {
            err << "recording stopped early: " << session.stats().error << '\n';
            break;
        }
    }
    const auto stats = session.stats();
    session.stop();
    out << "[4/6] wrote " << humanBytes(stats.bytes) << ", " << stats.encodedFrames
        << " frames, " << QString::number(stats.fps, 'f', 1) << " fps, encoder "
        << stats.encoder << '\n';

    const QString path = session.outputPath();
    const MediaInfo info = probeMedia(path);
    if (!info.valid) {
        err << "the recording is not readable: " << info.error << '\n';
        return 5;
    }
    out << "[5/6] verified: " << info.width << 'x' << info.height << ' ' << info.videoCodec
        << ", " << info.audioStreams << " audio stream(s), "
        << QString::number(info.durationMs / 1000.0, 'f', 1) << " s\n";

    const bool journalGone = !QFileInfo::exists(journalPathFor(path));
    out << "[6/6] recovery journal cleared: " << (journalGone ? "yes" : "no") << '\n';

    const bool ok = info.valid && info.durationMs > 1000 && journalGone && stats.encodedFrames > 30;
    out << (ok ? "SELF-TEST PASSED\n" : "SELF-TEST FAILED\n");
    capture.stop();
    audio.stop();
    return ok ? 0 : 1;
}

int runRecovery(const QString &dir)
{
    QTextStream out(stdout);
    const QVector<RecoveryItem> items = scanRecoverable(dir);
    if (items.isEmpty()) {
        out << "No interrupted recording found in " << dir << '\n';
        return 1;
    }
    int failed = 0;
    for (const RecoveryItem &item : items) {
        QString recovered;
        QString error;
        if (recoverItem(item, &recovered, &error)) {
            const MediaInfo info = probeMedia(recovered);
            out << "Recovered " << QFileInfo(recovered).fileName() << ": "
                << QString::number(info.durationMs / 1000.0, 'f', 1) << " s, " << info.width << 'x'
                << info.height << '\n';
        } else {
            ++failed;
            out << "Could not recover " << item.videoPath << ": " << error << '\n';
        }
    }
    return failed == 0 ? 0 : 1;
}

int runCrashWriter(const QString &outputDir, int seconds)
{
    installLogHandler();
    ensureDir(outputDir);
    CaptureEngine capture;
    SourceSettings source;
    source.kind = CaptureKind::TestPattern;
    if (!capture.start(source, 1280, 720, 30))
        return 3;
    if (!waitFor([&] { return capture.running(); }, 5000))
        return 3;
    AudioEngine audio;
    audio.start();
    AudioProfile silent;
    silent.micEnabled = false;
    silent.desktopEnabled = false;
    silent.appsEnabled = false;
    silent.trackCount = 1;
    audio.setProfiles(silent, silent);

    AppSettings settings = AppSettings::defaults();
    settings.recordingsDir = outputDir;
    settings.recordingVideo.width = 1280;
    settings.recordingVideo.height = 720;
    settings.recordingVideo.fps = 30;
    settings.recordingAudio = silent;
    MediaSession session(MediaSession::Mode::Record, &capture, &audio);
    QString error;
    if (!session.start(settings, &error))
        return 4;
    for (int i = 0; i < seconds * 10; ++i)
        pump(100);
    // Deliberately do not stop: the test kills this process to simulate a crash.
    QTextStream(stdout) << session.outputPath() << '\n';
    QTextStream(stdout).flush();
    return 0;
}

} // namespace nb
