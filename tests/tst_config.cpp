// SPDX-License-Identifier: GPL-3.0-or-later
#include "config/Config.h"
#include "core/Core.h"

#include <QFile>
#include <QJsonDocument>
#include <QSet>
#include <QTemporaryDir>
#include <QtTest>

using namespace nb;

class TestConfig : public QObject {
    Q_OBJECT
private slots:
    void defaultsAreValid()
    {
        AppSettings s = AppSettings::defaults();
        QVERIFY(s.isValid());
        QVERIFY(!s.recordingsDir.isEmpty());
        QCOMPARE(s.recordingAudio.trackCount, 2);
        QCOMPARE(s.recordingVideo.fps, 60);
        QVERIFY(s.vr.video.width > 0);
    }

    void roundTrip()
    {
        AppSettings s = AppSettings::defaults();
        s.recordingsDir = QStringLiteral("/tmp/nebula-tests");
        s.recordingVideo.width = 2560;
        s.recordingVideo.height = 1440;
        s.recordingVideo.fps = 120;
        s.recordingVideo.codec = Codec::HEVC;
        s.recordingVideo.tenBit = true;
        s.recordingVideo.colorFormat = QStringLiteral("p010le");
        s.recordingVideo.quality = QualityPreset::HighQuality;
        s.stream.streamKey = QStringLiteral("key-abc-123");
        s.stream.provider = StreamProvider::Twitch;
        s.recordingAudio.apps.append({QStringLiteral("Roblox"), QStringLiteral("roblox.0"),
                                      QStringLiteral("Roblox"), true, 0.8});
        s.recordingAudio.apps.append({QStringLiteral("Discord"), QStringLiteral("discord.1"),
                                      QStringLiteral("Discord"), false, 1.0});

        const QJsonObject json = s.toJson();
        const AppSettings back = AppSettings::fromJson(json);
        QCOMPARE(back.recordingVideo.width, 2560);
        QCOMPARE(back.recordingVideo.fps, 120);
        QCOMPARE(back.recordingVideo.codec, Codec::HEVC);
        QVERIFY(back.recordingVideo.tenBit);
        QCOMPARE(back.stream.streamKey, QStringLiteral("key-abc-123"));
        QCOMPARE(back.recordingAudio.apps.size(), 2);
        QCOMPARE(back.recordingAudio.apps.at(1).appName, QStringLiteral("Discord"));
        QVERIFY(!back.recordingAudio.apps.at(1).enabled);
        QCOMPARE(back.recordingAudio.apps.at(0).volume, 0.8);
        QCOMPARE(back, s);
    }

    void sanitizeOddSizeAndRange()
    {
        AppSettings s = AppSettings::defaults();
        s.recordingVideo.width = 1921;
        s.recordingVideo.height = 1081;
        s.recordingVideo.fps = 37;
        s.recordingVideo.bitrateKbps = 10;
        s.recordingAudio.trackCount = 9;
        s.container = QStringLiteral("avi");
        s.sanitize();
        QCOMPARE(s.recordingVideo.width, 1920);
        QCOMPARE(s.recordingVideo.height, 1080);
        QCOMPARE(s.recordingVideo.fps, 37); // free value inside 1..240 is kept
        QVERIFY(s.recordingVideo.bitrateKbps >= 500);
        QCOMPARE(s.recordingAudio.trackCount, 4);
        QCOMPARE(s.container, QStringLiteral("mkv"));
    }

    void h264CannotBeTenBit()
    {
        AppSettings s = AppSettings::defaults();
        s.recordingVideo.codec = Codec::H264;
        s.recordingVideo.tenBit = true;
        s.sanitize();
        QVERIFY(!s.recordingVideo.tenBit);
    }

    void storePersistsWithTightPermissions()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.path() + QStringLiteral("/settings.json");
        SettingsStore store(path);
        store.settings().stream.streamKey = QStringLiteral("secret-key");
        store.settings().recordingsDir = dir.path();
        QString err;
        QVERIFY2(store.save(&err), qPrintable(err));

        SettingsStore reloaded(path);
        QVERIFY2(reloaded.load(&err), qPrintable(err));
        QCOMPARE(reloaded.settings().stream.streamKey, QStringLiteral("secret-key"));

        const QFile::Permissions p = QFile(path).permissions();
        QVERIFY(p.testFlag(QFileDevice::ReadOwner));
        QVERIFY(!p.testFlag(QFileDevice::ReadGroup));
        QVERIFY(!p.testFlag(QFileDevice::ReadOther));
    }

    void storeHandlesBrokenJson()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.path() + QStringLiteral("/broken.json");
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("{ this is not json ");
        f.close();
        SettingsStore store(path);
        QString err;
        QVERIFY(!store.load(&err));
        QVERIFY(!err.isEmpty());
        QVERIFY(store.settings().isValid()); // defaults survive
    }

    void appSelectionsKeepOrderAndVolumes()
    {
        AudioProfile a;
        a.apps = {{QStringLiteral("Roblox"), QStringLiteral("n1"), QStringLiteral("Roblox"), true, 0.5},
                  {QStringLiteral("Discord"), QStringLiteral("n2"), QStringLiteral("Discord"), false, 1.2}};
        const AppSettings s = AppSettings::fromJson(AppSettings::defaults().toJson());
        Q_UNUSED(s);
        const QJsonObject o = AppSettings::defaults().toJson();
        AppSettings custom = AppSettings::fromJson(o);
        custom.recordingAudio = a;
        const AppSettings back = AppSettings::fromJson(custom.toJson());
        QCOMPARE(back.recordingAudio.apps.size(), 2);
        QCOMPARE(back.recordingAudio.apps.at(0).nodeName, QStringLiteral("n1"));
        QCOMPARE(back.recordingAudio.apps.at(1).volume, 1.2);
    }

    void trackHelpers()
    {
        TrackSelection t{true, false, true};
        QCOMPARE(trackListLabel(t), QStringLiteral("Desktop + Apps"));
        TrackSelection empty{false, false, false};
        QCOMPARE(trackListLabel(empty), QStringLiteral("Silent"));
    }

    void providerUrls()
    {
        QVERIFY(streamProviderUrl(StreamProvider::YouTube).startsWith(QStringLiteral("rtmp://")));
        QVERIFY(streamProviderUrl(StreamProvider::Twitch).contains(QStringLiteral("twitch")));
        QVERIFY(streamProviderUrl(StreamProvider::Custom).isEmpty());
        QCOMPARE(providerMaxKbps(StreamProvider::Twitch), 8500);
    }

    void filenameTemplateRendersTokens()
    {
        AppSettings s = AppSettings::defaults();
        s.filenameTemplate = QStringLiteral("{date}_{time}_{codec}_{resolution}_{fps}");
        s.dateFormat = QStringLiteral("yyyyMMdd");
        s.timeFormat = QStringLiteral("HHmmss");
        VideoSettings v;
        v.width = 2560;
        v.height = 1440;
        v.fps = 60;
        v.codec = Codec::HEVC;
        const QDateTime dt(QDate(2026, 12, 14), QTime(21, 5, 9));
        QCOMPARE(recordingBaseName(s, v, dt),
                 QStringLiteral("20261214_210509_HEVC_2560x1440_60"));

        s.filenameTemplate = QStringLiteral("../bad:name?");
        const QString safe = recordingBaseName(s, v, dt);
        QVERIFY(!safe.contains(QLatin1Char('/')));
        QVERIFY(!safe.contains(QLatin1Char(':')));
        QVERIFY(!safe.contains(QLatin1Char('?')));

        s.filenameTemplate = QStringLiteral("   ");
        QVERIFY(!recordingBaseName(s, v, dt).isEmpty());
    }

    void builtInPresetsAreStable()
    {
        const QVector<VideoPreset> presets = builtInVideoPresets();
        QCOMPARE(presets.size(), 5);
        QSet<QString> ids;
        for (const VideoPreset &p : presets) {
            QVERIFY(p.builtin);
            QVERIFY(!p.id.isEmpty());
            QVERIFY(!ids.contains(p.id));
            ids.insert(p.id);
        }
        QVERIFY(ids.contains(QStringLiteral("4k120")));
        const VideoPreset *found = findVideoPreset({}, QStringLiteral("Small Files"));
        QVERIFY(found != nullptr);
        QCOMPARE(found->video.codec, Codec::HEVC);
        QCOMPARE(found->video.mode, BitrateMode::Quality);
    }

    void customPresetsRoundTrip()
    {
        AppSettings s = AppSettings::defaults();
        VideoPreset p;
        p.id = QStringLiteral("custom-test");
        p.name = QStringLiteral("Test preset");
        p.video.width = 1280;
        p.video.height = 720;
        p.video.fps = 30;
        p.video.mode = BitrateMode::Vbr;
        p.video.bitrateKbps = 6000;
        p.video.maxBitrateKbps = 9000;
        p.video.scaling = QStringLiteral("lanczos");
        p.video.encoderPreset = QStringLiteral("p6");
        s.customPresets.append(p);
        const AppSettings back = AppSettings::fromJson(s.toJson());
        QCOMPARE(back.customPresets.size(), 1);
        QCOMPARE(back.customPresets.at(0).video.mode, BitrateMode::Vbr);
        QCOMPARE(back.customPresets.at(0).video.scaling, QStringLiteral("lanczos"));
        QCOMPARE(back.customPresets.at(0).video.encoderPreset, QStringLiteral("p6"));
        QCOMPARE(back.customPresets.at(0).video.maxBitrateKbps, 9000);
    }

    void overlaySettingsRoundTrip()
    {
        AppSettings s = AppSettings::defaults();
        QVERIFY(s.overlay.enabled);
        QCOMPARE(s.overlay.toggleOverlay, QStringLiteral("Meta+Shift+Z"));
        QVERIFY(!s.screenshotsDir.isEmpty());
        s.overlay.enabled = false;
        s.overlay.toggleOverlay = QStringLiteral("Meta+Shift+F8");
        s.overlay.toggleRecording = QStringLiteral("Meta+Shift+F9");
        s.overlay.monitorIndex = 1;
        s.overlay.monitorName = QStringLiteral("DP-1");
        s.overlay.displayId = QStringLiteral("edid:Sceptre|J20|ABC123");
        s.overlay.displayConnector = QStringLiteral("DP-1");
        s.overlay.displayManufacturer = QStringLiteral("Sceptre");
        s.overlay.displayModel = QStringLiteral("J20");
        s.overlay.displaySerial = QStringLiteral("ABC123");
        s.overlay.rememberMonitor = true;
        s.overlay.dimOpacity = 88;
        s.overlay.hideFromCapture = false;
        const AppSettings back = AppSettings::fromJson(s.toJson());
        QVERIFY(!back.overlay.enabled);
        QCOMPARE(back.overlay.toggleOverlay, QStringLiteral("Meta+Shift+F8"));
        QCOMPARE(back.overlay.monitorIndex, 1);
        QCOMPARE(back.overlay.monitorName, QStringLiteral("DP-1"));
        QCOMPARE(back.overlay.displayId, QStringLiteral("edid:Sceptre|J20|ABC123"));
        QCOMPARE(back.overlay.displayConnector, QStringLiteral("DP-1"));
        QCOMPARE(back.overlay.displayManufacturer, QStringLiteral("Sceptre"));
        QCOMPARE(back.overlay.displayModel, QStringLiteral("J20"));
        QCOMPARE(back.overlay.displaySerial, QStringLiteral("ABC123"));
        QCOMPARE(back.overlay.dimOpacity, 88);
        QVERIFY(!back.overlay.hideFromCapture);
        QCOMPARE(back.screenshotsDir, s.screenshotsDir);
    }

    void overlaySettingsAreSanitized()
    {
        AppSettings s = AppSettings::defaults();
        s.overlay.dimOpacity = 4;
        s.overlay.monitorIndex = 99;
        s.overlay.toggleOverlay.clear();
        s.overlay.toggleRecording.clear();
        s.sanitize();
        QCOMPARE(s.overlay.dimOpacity, 20);
        QCOMPARE(s.overlay.monitorIndex, 32);
        QCOMPARE(s.overlay.toggleOverlay, QStringLiteral("Meta+Shift+Z"));
        QCOMPARE(s.overlay.toggleRecording, QStringLiteral("Meta+Shift+F9"));
    }

    void newVideoFieldsAreSanitized()
    {
        AppSettings s = AppSettings::defaults();
        s.recordingVideo.scaling = QStringLiteral("magic");
        s.recordingVideo.encoderPreset = QStringLiteral("p99");
        s.recordingVideo.customOptions = QStringLiteral("aq-strength=7;rc=bad;tune=hq;x=1");
        s.recordingVideo.mode = BitrateMode::Cbr;
        s.recordingVideo.quality = QualityPreset::Maximum;
        s.lowSpaceWarningGb = 0;
        s.cleanupKeepDays = 0;
        s.filenameTemplate = QStringLiteral("a/b");
        s.sanitize();
        QCOMPARE(s.recordingVideo.scaling, QStringLiteral("bilinear"));
        QVERIFY(s.recordingVideo.encoderPreset.isEmpty());
        QVERIFY(s.recordingVideo.customOptions.contains(QStringLiteral("aq-strength=7")));
        QVERIFY(s.recordingVideo.customOptions.contains(QStringLiteral("tune=hq")));
        QVERIFY(!s.recordingVideo.customOptions.contains(QStringLiteral("rc=bad")));
        QCOMPARE(s.recordingVideo.mode, BitrateMode::Cbr);
        QCOMPARE(s.recordingVideo.quality, QualityPreset::Maximum);
        QCOMPARE(s.lowSpaceWarningGb, 1);
        QCOMPARE(s.cleanupKeepDays, 1);
        QCOMPARE(s.filenameTemplate, QStringLiteral("ab"));
    }
};

QTEST_GUILESS_MAIN(TestConfig)
#include "tst_config.moc"
