// SPDX-License-Identifier: GPL-3.0-or-later
#include "config/BitratePlanner.h"

#include <QtTest>

using namespace nb;

class TestPlanner : public QObject {
    Q_OBJECT
private slots:
    void bppOrdering()
    {
        const double small = BitratePlanner::bitsPerPixel(QualityPreset::SmallFiles, Codec::H264, false);
        const double balanced = BitratePlanner::bitsPerPixel(QualityPreset::Balanced, Codec::H264, false);
        const double high = BitratePlanner::bitsPerPixel(QualityPreset::HighQuality, Codec::H264, false);
        QVERIFY(small < balanced);
        QVERIFY(balanced < high);
        QVERIFY(BitratePlanner::bitsPerPixel(QualityPreset::Balanced, Codec::HEVC, false) < balanced);
    }

    void autoBitrateScales()
    {
        VideoSettings v;
        v.width = 1920;
        v.height = 1080;
        v.fps = 60;
        const int a = BitratePlanner::autoBitrateKbps(v);
        v.fps = 120;
        const int b = BitratePlanner::autoBitrateKbps(v);
        QVERIFY(b > a);
        v.width = 3840;
        v.height = 2160;
        v.fps = 60;
        const int c = BitratePlanner::autoBitrateKbps(v);
        QVERIFY(c > a);
        QVERIFY(c <= 200000);
        QVERIFY(a >= 800);
    }

    void qualityModePlansConstantQuality()
    {
        VideoSettings v;
        v.mode = BitrateMode::Quality;
        v.quality = QualityPreset::HighQuality;
        EncoderPlan p = BitratePlanner::plan(v, true, true);
        QCOMPARE(p.encoderName, QStringLiteral("h264_nvenc"));
        QVERIFY(p.hardware);
        QCOMPARE(p.bitrateKbps, 0);
        QVERIFY(p.maxBitrateKbps > 0);
        QCOMPARE(p.qualityValue, 19);
        QCOMPARE(p.accelPreset, QStringLiteral("p6"));
        QCOMPARE(p.pixFmt, QStringLiteral("yuv420p"));
    }

    void softwareFallback()
    {
        VideoSettings v;
        v.codec = Codec::HEVC;
        v.encoder = EncoderPreference::Hardware;
        EncoderPlan p = BitratePlanner::plan(v, false, true);
        QCOMPARE(p.encoderName, QStringLiteral("libx265"));
        QVERIFY(!p.hardware);
        QVERIFY(!p.reason.isEmpty());
    }

    void tenBitOnlyForHevc()
    {
        VideoSettings v;
        v.codec = Codec::HEVC;
        v.tenBit = true;
        EncoderPlan p = BitratePlanner::plan(v, true, true);
        QCOMPARE(p.depth, PixelDepth::Ten);
        QCOMPARE(p.pixFmt, QStringLiteral("p010le"));
        QCOMPARE(p.profile, QStringLiteral("main10"));

        VideoSettings h264;
        h264.codec = Codec::H264;
        h264.tenBit = true;
        EncoderPlan p2 = BitratePlanner::plan(h264, true, true);
        QCOMPARE(p2.depth, PixelDepth::Eight);
        QCOMPARE(p2.pixFmt, QStringLiteral("yuv420p"));
    }

    void manualBounds()
    {
        VideoSettings v;
        v.mode = BitrateMode::Manual;
        v.bitrateKbps = 20000;
        v.minBitrateKbps = 25000;
        v.maxBitrateKbps = 30000;
        BitratePlanner::normalizeManual(v);
        QCOMPARE(v.bitrateKbps, 25000);
        EncoderPlan p = BitratePlanner::plan(v, true, false);
        QCOMPARE(p.bitrateKbps, 25000);
        QCOMPARE(p.minBitrateKbps, 25000);
        QCOMPARE(p.maxBitrateKbps, 30000);
        QVERIFY(!p.useCbr);
    }

    void estimateGrowsWithQuality()
    {
        VideoSettings v;
        v.mode = BitrateMode::Quality;
        v.quality = QualityPreset::SmallFiles;
        const SizeEstimate small = BitratePlanner::estimate(v, 192, 2);
        v.quality = QualityPreset::HighQuality;
        const SizeEstimate high = BitratePlanner::estimate(v, 192, 2);
        QVERIFY(high.bytesPerHour > small.bytesPerHour);
        QVERIFY(small.audioBytesPerHour > 0);
        QCOMPARE(small.audioKbps, 384);
    }

    void sizeCapSeconds()
    {
        VideoSettings v;
        v.mode = BitrateMode::Manual;
        v.bitrateKbps = 8000;
        v.maxFileSizeMb = 1024;
        const qint64 cap = qint64(v.maxFileSizeMb) * 1024 * 1024;
        const qint64 s = BitratePlanner::secondsUntilSizeCap(v, cap);
        // 8 Mbit/s video => 1 MiB/s, so ~1024 s for 1 GiB.
        QVERIFY(s > 900 && s < 1200);
        QCOMPARE(BitratePlanner::secondsUntilSizeCap(v, 0), qint64(0));
    }

    void clampHelper()
    {
        VideoSettings v;
        v.minBitrateKbps = 4000;
        v.maxBitrateKbps = 9000;
        QCOMPARE(BitratePlanner::clampBitrate(1000, v), 4000);
        QCOMPARE(BitratePlanner::clampBitrate(50000, v), 9000);
        QCOMPARE(BitratePlanner::clampBitrate(6000, v), 6000);
    }

    void limitsByCodec()
    {
        QCOMPARE(BitratePlanner::maxWidth(Codec::H264, false), 4096);
        QCOMPARE(BitratePlanner::maxWidth(Codec::HEVC, true), 8192);
    }

    void maximumQualityIsHighest()
    {
        const double high = BitratePlanner::bitsPerPixel(QualityPreset::HighQuality, Codec::H264, false);
        const double max = BitratePlanner::bitsPerPixel(QualityPreset::Maximum, Codec::H264, false);
        QVERIFY(max > high);
        QCOMPARE(BitratePlanner::qualityValue(QualityPreset::Maximum, Codec::H264, BitrateMode::Quality), 15);
        QCOMPARE(BitratePlanner::accelPreset(QualityPreset::Maximum), QStringLiteral("p7"));
    }

    void cbrPlanIsFixed()
    {
        VideoSettings v;
        v.mode = BitrateMode::Cbr;
        v.bitrateKbps = 8000;
        EncoderPlan p = BitratePlanner::plan(v, true, false);
        QVERIFY(p.useCbr);
        QCOMPARE(p.bitrateKbps, 8000);
        QCOMPARE(p.minBitrateKbps, 8000);
        QCOMPARE(p.maxBitrateKbps, 8000);
        QVERIFY(p.reason.contains(QStringLiteral("Constant")));
    }

    void vbrPlanUsesTargetAndMaximum()
    {
        VideoSettings v;
        v.mode = BitrateMode::Vbr;
        v.bitrateKbps = 10000;
        v.maxBitrateKbps = 16000;
        EncoderPlan p = BitratePlanner::plan(v, true, false);
        QVERIFY(!p.useCbr);
        QCOMPARE(p.bitrateKbps, 10000);
        QCOMPARE(p.maxBitrateKbps, 16000);
        QCOMPARE(p.minBitrateKbps, 6000);
    }

    void estimateForDuration()
    {
        VideoSettings v;
        v.mode = BitrateMode::Cbr;
        v.bitrateKbps = 8000;
        const qint64 tenMinutes = BitratePlanner::bytesForDuration(v, 192, 1, 600.0);
        const qint64 twentyMinutes = BitratePlanner::bytesForDuration(v, 192, 1, 1200.0);
        QVERIFY(tenMinutes > 0);
        QVERIFY(twentyMinutes > tenMinutes);
        QVERIFY(BitratePlanner::isQualityDriven(BitrateMode::Quality));
        QVERIFY(BitratePlanner::isQualityDriven(BitrateMode::Vbr));
        QVERIFY(!BitratePlanner::isQualityDriven(BitrateMode::Cbr));
        QCOMPARE(BitratePlanner::bytesForDuration(v, 192, 1, 0.0), qint64(0));
    }
};

QTEST_GUILESS_MAIN(TestPlanner)
#include "tst_planner.moc"
