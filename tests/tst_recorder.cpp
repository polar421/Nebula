// SPDX-License-Identifier: GPL-3.0-or-later
// End-to-end encode test: one capture pipeline feeding two independent
// encoders, exactly like recording at one resolution while streaming at another.
#include "audio/AudioEngine.h"
#include "capture/CaptureEngine.h"
#include "config/Config.h"
#include "core/Core.h"
#include "encode/HardwareCaps.h"
#include "output/MediaSession.h"
#include "output/Recovery.h"
#include "output/Remux.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QProcess>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>

using namespace nb;

namespace {

void pump(int ms)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(5);
    }
}

AppSettings recordingSettings(const QString &dir, int width, int height, int fps, Codec codec)
{
    AppSettings s = AppSettings::defaults();
    s.recordingsDir = dir;
    s.container = QStringLiteral("mkv");
    s.recordingSource.kind = CaptureKind::TestPattern;
    s.recordingVideo.width = width;
    s.recordingVideo.height = height;
    s.recordingVideo.fps = fps;
    s.recordingVideo.codec = codec;
    s.recordingVideo.mode = BitrateMode::Manual;
    s.recordingVideo.bitrateKbps = 6000;
    s.recordingVideo.maxFileSizeMb = 0;
    s.recordingAudio.micEnabled = false;
    s.recordingAudio.desktopEnabled = false;
    s.recordingAudio.trackCount = 1;
    return s;
}

} // namespace

class TestRecorder : public QObject {
    Q_OBJECT
private slots:
    void twoSessionsFromOneCapture()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        CaptureEngine capture;
        capture.start(recordingSettings(dir.path(), 1920, 1080, 60, Codec::H264).recordingSource,
                      1920, 1080, 60);
        QTRY_VERIFY_WITH_TIMEOUT(capture.running(), 8000);
        if (!capture.running())
            QSKIP("test pattern capture did not start");

        AudioEngine audio;
        audio.start();

        MediaSession first(MediaSession::Mode::Record, &capture, &audio);
        MediaSession second(MediaSession::Mode::Record, &capture, &audio);

        QString error;
        QVERIFY2(first.start(recordingSettings(dir.path(), 1920, 1080, 60, Codec::H264), &error),
                 qPrintable(error));
        QVERIFY2(second.start(recordingSettings(dir.path(), 1280, 720, 30, Codec::HEVC), &error),
                 qPrintable(error));

        pump(2200);

        const MediaSession::Stats a = first.stats();
        const MediaSession::Stats b = second.stats();
        QVERIFY2(a.encodedFrames > 20, qPrintable(QStringLiteral("first encoded %1 frames").arg(a.encodedFrames)));
        QVERIFY2(b.encodedFrames > 8, qPrintable(QStringLiteral("second encoded %1 frames").arg(b.encodedFrames)));
        QVERIFY(a.encoder.contains(QStringLiteral("nvenc")) || a.encoder.contains(QStringLiteral("x264")));
        QVERIFY(b.encoder.contains(QStringLiteral("nvenc")) || b.encoder.contains(QStringLiteral("x265")));

        const QString pathA = first.outputPath();
        const QString pathB = second.outputPath();
        first.stop();
        second.stop();
        capture.stop();
        audio.stop();

        const MediaInfo infoA = probeMedia(pathA);
        const MediaInfo infoB = probeMedia(pathB);
        QVERIFY2(infoA.valid, qPrintable(infoA.error));
        QVERIFY2(infoB.valid, qPrintable(infoB.error));

        QCOMPARE(infoA.width, 1920);
        QCOMPARE(infoA.height, 1080);
        QCOMPARE(infoB.width, 1280);
        QCOMPARE(infoB.height, 720);
        QVERIFY(infoA.durationMs > 1200);
        QVERIFY(infoB.durationMs > 1200);
        // A clean stop must remove the crash journal.
        QVERIFY(!QFileInfo::exists(journalPathFor(pathA)));
        QVERIFY(!QFileInfo::exists(journalPathFor(pathB)));
    }

    void encodesConfigurations_data()
    {
        QTest::addColumn<int>("width");
        QTest::addColumn<int>("height");
        QTest::addColumn<int>("fps");
        QTest::addColumn<int>("codec");
        QTest::addColumn<int>("mode");
        QTest::addColumn<int>("quality");
        QTest::addColumn<bool>("tenBit");
        QTest::addColumn<int>("kbps");
        QTest::addColumn<int>("maxKbps");

        QTest::newRow("1080p60-h264-quality")
            << 1920 << 1080 << 60 << int(Codec::H264) << int(BitrateMode::Quality)
            << int(QualityPreset::Balanced) << false << 12000 << 0;
        QTest::newRow("1440p60-hevc-quality")
            << 2560 << 1440 << 60 << int(Codec::HEVC) << int(BitrateMode::Quality)
            << int(QualityPreset::HighQuality) << false << 24000 << 0;
        QTest::newRow("4k60-hevc-quality")
            << 3840 << 2160 << 60 << int(Codec::HEVC) << int(BitrateMode::Quality)
            << int(QualityPreset::HighQuality) << false << 45000 << 0;
        QTest::newRow("4k120-hevc-quality")
            << 3840 << 2160 << 120 << int(Codec::HEVC) << int(BitrateMode::Quality)
            << int(QualityPreset::Balanced) << false << 45000 << 0;
        QTest::newRow("1080p120-h264-quality")
            << 1920 << 1080 << 120 << int(Codec::H264) << int(BitrateMode::Quality)
            << int(QualityPreset::Balanced) << false << 16000 << 0;
        QTest::newRow("1080p60-hevc-10bit")
            << 1920 << 1080 << 60 << int(Codec::HEVC) << int(BitrateMode::Quality)
            << int(QualityPreset::HighQuality) << true << 16000 << 0;
        QTest::newRow("720p30-h264-cbr")
            << 1280 << 720 << 30 << int(Codec::H264) << int(BitrateMode::Cbr)
            << int(QualityPreset::Balanced) << false << 4000 << 0;
        QTest::newRow("720p30-h264-vbr")
            << 1280 << 720 << 30 << int(Codec::H264) << int(BitrateMode::Vbr)
            << int(QualityPreset::Balanced) << false << 6000 << 9000;
        QTest::newRow("1080p60-h264-maximum")
            << 1920 << 1080 << 60 << int(Codec::H264) << int(BitrateMode::Quality)
            << int(QualityPreset::Maximum) << false << 20000 << 0;
    }

    void encodesConfigurations()
    {
        QFETCH(int, width);
        QFETCH(int, height);
        QFETCH(int, fps);
        QFETCH(int, codec);
        QFETCH(int, mode);
        QFETCH(int, quality);
        QFETCH(bool, tenBit);
        QFETCH(int, kbps);
        QFETCH(int, maxKbps);

        const HardwareCaps &caps = HardwareCaps::cached();
        const Codec c = Codec(codec);
        if (c == Codec::HEVC && !caps.hardwareAvailable(Codec::HEVC) && !caps.x265)
            QSKIP("No HEVC encoder on this machine");
        if (c == Codec::H264 && !caps.hardwareAvailable(Codec::H264) && !caps.x264)
            QSKIP("No H.264 encoder on this machine");
        if (tenBit && !caps.tenBitAvailable(Codec::HEVC))
            QSKIP("No 10-bit HEVC encoder on this machine");
        if (width >= 3840 && fps >= 120 && !caps.hardwareAvailable(Codec::HEVC))
            QSKIP("4K 120 FPS needs NVENC HEVC");

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        AppSettings s = recordingSettings(dir.path(), width, height, fps, c);
        s.recordingVideo.mode = BitrateMode(mode);
        s.recordingVideo.quality = QualityPreset(quality);
        s.recordingVideo.tenBit = tenBit;
        s.recordingVideo.bitrateKbps = kbps;
        s.recordingVideo.maxBitrateKbps = maxKbps;

        CaptureEngine capture;
        capture.start(s.recordingSource, width, height, fps);
        QTRY_VERIFY_WITH_TIMEOUT(capture.running(), 8000);
        if (!capture.running())
            QSKIP("test pattern capture did not start");

        AudioEngine audio;
        audio.start();
        MediaSession session(MediaSession::Mode::Record, &capture, &audio);
        QString error;
        QVERIFY2(session.start(s, &error), qPrintable(error));
        pump(1400);
        const MediaSession::Stats stats = session.stats();
        const QString path = session.outputPath();
        session.stop();
        capture.stop();
        audio.stop();

        QVERIFY2(stats.encodedFrames > 4,
                 qPrintable(QStringLiteral("only %1 frames encoded").arg(stats.encodedFrames)));
        QCOMPARE(stats.size, QSize(width, height));
        const MediaInfo info = probeMedia(path);
        QVERIFY2(info.valid, qPrintable(info.error));
        QCOMPARE(info.width, width);
        QCOMPARE(info.height, height);
        QCOMPARE(info.videoCodec, c == Codec::HEVC ? QStringLiteral("hevc") : QStringLiteral("h264"));
        if (fps >= 120)
            QVERIFY2(info.fps >= 100.0, qPrintable(QStringLiteral("fps=%1").arg(info.fps)));

        // The file must decode, not just carry a valid header.
        QProcess decode;
        decode.start(QStringLiteral("ffmpeg"),
                     {QStringLiteral("-v"), QStringLiteral("error"), QStringLiteral("-i"), path,
                      QStringLiteral("-frames:v"), QStringLiteral("1"), QStringLiteral("-f"),
                      QStringLiteral("null"), QStringLiteral("-")});
        QVERIFY(decode.waitForFinished(20000));
        QCOMPARE(decode.exitCode(), 0);
    }

    void softwareCbrKeepsRate()
    {
        const HardwareCaps &caps = HardwareCaps::cached();
        if (!caps.x264)
            QSKIP("No software H.264 encoder on this machine");

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        AppSettings s = recordingSettings(dir.path(), 1280, 720, 30, Codec::H264);
        s.recordingVideo.encoder = EncoderPreference::Software;
        s.recordingVideo.mode = BitrateMode::Cbr;
        s.recordingVideo.bitrateKbps = 4000;

        CaptureEngine capture;
        capture.start(s.recordingSource, 1280, 720, 30);
        QTRY_VERIFY_WITH_TIMEOUT(capture.running(), 8000);
        if (!capture.running())
            QSKIP("test pattern capture did not start");

        AudioEngine audio;
        audio.start();
        MediaSession session(MediaSession::Mode::Record, &capture, &audio);
        QString error;
        QVERIFY2(session.start(s, &error), qPrintable(error));
        pump(2600);
        const MediaSession::Stats stats = session.stats();
        const QString path = session.outputPath();
        session.stop();
        capture.stop();
        audio.stop();

        const MediaInfo info = probeMedia(path);
        QVERIFY2(info.valid, qPrintable(info.error));
        QVERIFY2(stats.encoder.contains(QStringLiteral("x264")),
                 qPrintable(QStringLiteral("encoder=%1").arg(stats.encoder)));
        // CBR filler data must keep the real file rate near the 4 Mbit/s target.
        QVERIFY2(info.bitrateKbps >= 3000 && info.bitrateKbps <= 5500,
                 qPrintable(QStringLiteral("measured %1 kbit/s").arg(info.bitrateKbps)));
    }

    void manualBitratePlanReachesEncoder()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        CaptureEngine capture;
        capture.start(recordingSettings(dir.path(), 1280, 720, 30, Codec::H264).recordingSource,
                      1280, 720, 30);
        QTRY_VERIFY_WITH_TIMEOUT(capture.running(), 8000);
        if (!capture.running())
            QSKIP("test pattern capture did not start");

        AudioEngine audio;
        audio.start();
        MediaSession session(MediaSession::Mode::Record, &capture, &audio);
        QString error;
        QVERIFY2(session.start(recordingSettings(dir.path(), 1280, 720, 30, Codec::H264), &error),
                 qPrintable(error));
        pump(1600);
        const MediaSession::Stats stats = session.stats();
        const QString path = session.outputPath();
        session.stop();
        capture.stop();
        audio.stop();

        QCOMPARE(stats.size, QSize(1280, 720));
        QVERIFY(stats.videoKbps > 0);
        QVERIFY(stats.bytes > 0);
        const MediaInfo info = probeMedia(path);
        QVERIFY(info.valid);
        QCOMPARE(info.width, 1280);
    }
};

QTEST_GUILESS_MAIN(TestRecorder)
#include "tst_recorder.moc"
