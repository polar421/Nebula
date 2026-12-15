// SPDX-License-Identifier: GPL-3.0-or-later
#include "config/Config.h"
#include "monitor/Performance.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

using namespace nb;

class TestPhase7 : public QObject {
    Q_OBJECT
private slots:
    void invalidSettingsJsonIsBackedUpAndDefaultsLoad()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("nebula.json"));
        {
            QFile f(path);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("{ this is not json ");
        }
        SettingsStore store(path);
        QString error;
        QVERIFY(!store.load(&error));
        QVERIFY2(error.contains(QStringLiteral("Invalid settings JSON")), qPrintable(error));
        QVERIFY(QFile::exists(path + QStringLiteral(".invalid")));
        QVERIFY(store.lastWarning().contains(QStringLiteral("backup")));
        QVERIFY(store.settings().isValid());
        QCOMPARE(store.settings().version, 3);
        // The invalid original is preserved for the user.
        QFile backup(path + QStringLiteral(".invalid"));
        QVERIFY(backup.open(QIODevice::ReadOnly));
        QVERIFY(backup.readAll().contains("this is not json"));
    }

    void nonObjectSettingsJsonIsBackedUp()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("nebula.json"));
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("[1, 2, 3]");
        f.close();
        SettingsStore store(path);
        QString error;
        QVERIFY(!store.load(&error));
        QVERIFY(error.contains(QStringLiteral("Invalid settings JSON")));
        QVERIFY(QFile::exists(path + QStringLiteral(".invalid")));
    }

    void validSettingsClearWarning()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("nebula.json"));
        SettingsStore store(path);
        QString error;
        QVERIFY(store.save(&error));
        QVERIFY(store.load(&error));
        QVERIFY(store.lastWarning().isEmpty());
    }

    void version2SettingsMigrateToVersion3()
    {
        AppSettings s = AppSettings::defaults();
        QJsonObject o = s.toJson();
        o[QStringLiteral("version")] = 2;
        o.remove(QStringLiteral("unified_profiles"));
        o.remove(QStringLiteral("legacy_profiles_migrated"));
        const AppSettings migrated = AppSettings::fromJson(o);
        QCOMPARE(migrated.version, 3);
        QVERIFY(migrated.isValid());
        QVERIFY(migrated.autoProfileSwitching);
        QVERIFY(!migrated.legacyProfilesMigrated);
        QCOMPARE(migrated.overlay.overlayScale, 100);
        QVERIFY(migrated.overlay.showRecording);
    }

    void unifiedProfileRoundTripAndValidation()
    {
        UnifiedProfile p;
        p.id = QStringLiteral("test-profile");
        p.name = QStringLiteral("Test 4K120");
        p.note = QStringLiteral("unit test");
        p.category = QStringLiteral("Testing");
        p.type = QStringLiteral("combined");
        p.hasRecording = true;
        p.hasStreaming = true;
        p.hasVr = true;
        p.recordingVideo.width = 3840;
        p.recordingVideo.height = 2160;
        p.recordingVideo.fps = 120;
        p.recordingVideo.codec = Codec::HEVC;
        p.recordingVideo.quality = QualityPreset::HighQuality;
        p.recordingAudio.apps.append({QStringLiteral("Discord"), QStringLiteral("discord"), QStringLiteral("Discord"), true, 1.0});
        p.streamingVideo.width = 2560;
        p.streamingVideo.height = 1440;
        p.streamingVideo.fps = 60;
        p.streamingAudio.audioBitrateKbps = 160;
        p.stream.streamKey = QStringLiteral("secret-live-key");
        StreamDestination d;
        d.id = QStringLiteral("custom-1");
        d.name = QStringLiteral("Custom");
        d.provider = StreamProvider::Custom;
        d.serverUrl = QStringLiteral("rtmp://127.0.0.1/live");
        d.streamKey = QStringLiteral("secret-destination-key");
        p.stream.destinations.append(d);
        p.stream.activeDestinationId = d.id;
        p.stream.serverUrl = QStringLiteral("rtmps://example.invalid/live/secret-url-live-key");
        d.serverUrl = QStringLiteral("rtmps://example.invalid/live/secret-url-dest-key");
        p.stream.destinations[0] = d;
        p.vrPreferredRuntime = QStringLiteral("wivrn");
        p.vrCaptureSource = QStringLiteral("mirror");
        p.vrGameAudioRecording = true;
        p.vrHeadsetMicRecording = true;

        const QJsonObject json = unifiedProfileToJson(p);
        const QString text = QString::fromUtf8(QJsonDocument(json).toJson());
        QVERIFY(!text.contains(QStringLiteral("secret-live-key")));
        QVERIFY(!text.contains(QStringLiteral("secret-destination-key")));
        QVERIFY(!text.contains(QStringLiteral("secret-url-live-key")));
        QVERIFY(!text.contains(QStringLiteral("secret-url-dest-key")));
        QVERIFY(!text.contains(QStringLiteral("server_url")));
        QVERIFY(text.contains(QStringLiteral("custom-1")));

        UnifiedProfile back;
        QString error;
        QJsonObject wrapper;
        wrapper[QStringLiteral("format")] = QStringLiteral("nebula-profile");
        wrapper[QStringLiteral("version")] = 1;
        wrapper[QStringLiteral("profile")] = json;
        QVERIFY2(unifiedProfileFromJson(wrapper, &back, &error), qPrintable(error));
        QCOMPARE(back.name, p.name);
        QCOMPARE(back.type, p.type);
        QCOMPARE(back.category, p.category);
        QCOMPARE(back.recordingVideo.width, 3840);
        QCOMPARE(back.recordingVideo.fps, 120);
        QCOMPARE(back.streamingVideo.width, 2560);
        QCOMPARE(back.vrPreferredRuntime, QStringLiteral("wivrn"));
        QVERIFY(back.stream.streamKey.isEmpty());
        QVERIFY(back.stream.serverUrl.isEmpty());
        QVERIFY(back.stream.destinations.first().streamKey.isEmpty());
        QVERIFY(back.stream.destinations.first().serverUrl.isEmpty());
        QVERIFY(back.builtin == false);

        QJsonObject badType = json;
        badType[QStringLiteral("type")] = QStringLiteral("shell");
        QVERIFY(!unifiedProfileFromJson(badType, nullptr, &error));

        QJsonObject badVideo = json;
        QJsonObject rec = badVideo.value(QStringLiteral("recording")).toObject();
        QJsonObject video = rec.value(QStringLiteral("video")).toObject();
        video[QStringLiteral("width")] = 7;
        rec[QStringLiteral("video")] = video;
        badVideo[QStringLiteral("recording")] = rec;
        QVERIFY(!unifiedProfileFromJson(badVideo, nullptr, &error));

        QJsonObject badDir = json;
        QJsonObject rec2 = badDir.value(QStringLiteral("recording")).toObject();
        rec2[QStringLiteral("recordings_dir")] = QStringLiteral("/etc/nebula");
        badDir[QStringLiteral("recording")] = rec2;
        QVERIFY(!unifiedProfileFromJson(badDir, nullptr, &error));

        QJsonObject traversal = json;
        QJsonObject rec3 = traversal.value(QStringLiteral("recording")).toObject();
        rec3[QStringLiteral("recordings_dir")] = QStringLiteral("../../outside");
        traversal[QStringLiteral("recording")] = rec3;
        QVERIFY(!unifiedProfileFromJson(traversal, nullptr, &error));

        // Path allowlist: home, media mounts and temp folders are valid recording
        // targets; system folders, traversal and other roots are rejected.
        QVERIFY(isSafeProfileRecordingsDir(QString()));
        QVERIFY(isSafeProfileRecordingsDir(QDir::homePath() + QStringLiteral("/Videos/Nebula")));
        QVERIFY(isSafeProfileRecordingsDir(QStringLiteral("/run/media/polar/disk/Videos")));
        QVERIFY(isSafeProfileRecordingsDir(QStringLiteral("/tmp/nebula-test/videos")));
        QVERIFY(!isSafeProfileRecordingsDir(QStringLiteral("/etc/nebula")));
        QVERIFY(!isSafeProfileRecordingsDir(QStringLiteral("/usr/local/videos")));
        QVERIFY(!isSafeProfileRecordingsDir(QStringLiteral("/var/lib/nebula")));
        QVERIFY(!isSafeProfileRecordingsDir(QStringLiteral("/tmp/../etc/videos")));
        QVERIFY(!isSafeProfileRecordingsDir(QStringLiteral("relative/videos")));

        // Combined profiles without a vr block do not enable VR.
        QJsonObject combined;
        combined[QStringLiteral("name")] = QStringLiteral("Combined No VR");
        combined[QStringLiteral("type")] = QStringLiteral("combined");
        UnifiedProfile cP;
        QVERIFY2(unifiedProfileFromJson(combined, &cP, &error), qPrintable(error));
        QVERIFY(!cP.hasVr);
        QVERIFY(cP.hasRecording && cP.hasStreaming);
        combined[QStringLiteral("vr")] = QJsonObject{{QStringLiteral("enabled"), false}};
        QVERIFY2(unifiedProfileFromJson(combined, &cP, &error), qPrintable(error));
        QVERIFY(cP.hasVr);
        QVERIFY(!cP.vrEnabled);
    }

    void sanitizeProfilesStripsKeysAndBadReferences()
    {
        AppSettings s = AppSettings::defaults();
        UnifiedProfile p;
        p.id = QStringLiteral("p1");
        p.name = QStringLiteral("Profile One");
        p.type = QStringLiteral("combined");
        p.hasRecording = true;
        p.recordingVideo.width = 1920;
        p.stream.streamKey = QStringLiteral("top-secret");
        StreamDestination d;
        d.id = QStringLiteral("dest-1");
        d.name = QStringLiteral("Twitch");
        d.provider = StreamProvider::Twitch;
        d.streamKey = QStringLiteral("dest-secret");
        d.serverUrl = QStringLiteral("rtmp://example.invalid/live/secret-url-key");
        p.stream.serverUrl = QStringLiteral("rtmp://example.invalid/live/secret-url-key");
        p.stream.destinations.append(d);
        p.stream.activeDestinationId = d.id;
        s.unifiedProfiles.append(p);
        UnifiedProfile p2 = p;
        p2.id = QStringLiteral("p1");
        p2.name = QStringLiteral("Profile One");
        s.unifiedProfiles.append(p2);
        GameProfileAssignment g;
        g.id = QStringLiteral("game-x");
        g.application = QStringLiteral("Roblox");
        g.pattern = QStringLiteral("[invalid-regex");
        g.matchType = QStringLiteral("regex");
        g.profileId = QStringLiteral("missing");
        s.gameAssignments.append(g);
        s.activeProfileId = QStringLiteral("Profile One");
        s.defaultProfileId = QStringLiteral("missing");
        s.overlay.overlayScale = 400;
        s.sanitize();
        QCOMPARE(s.version, 3);
        QCOMPARE(s.unifiedProfiles.size(), 1);
        QVERIFY(s.unifiedProfiles.first().stream.streamKey.isEmpty());
        QVERIFY(s.unifiedProfiles.first().stream.serverUrl.isEmpty());
        QVERIFY(s.unifiedProfiles.first().stream.destinations.first().streamKey.isEmpty());
        QVERIFY(s.unifiedProfiles.first().stream.destinations.first().serverUrl.isEmpty());
        QCOMPARE(s.activeProfileId, QStringLiteral("p1"));
        QVERIFY(s.defaultProfileId.isEmpty());
        QVERIFY(s.gameAssignments.isEmpty());
        QCOMPARE(s.overlay.overlayScale, 125);
    }

    void benchmarkResultsAreBoundedAndRoundTrip()
    {
        AppSettings s = AppSettings::defaults();
        for (int i = 0; i < 35; ++i) {
            BenchmarkResult b;
            b.id = QString::number(i);
            b.kind = QStringLiteral("encoder");
            b.label = QStringLiteral("Run %1").arg(i);
            b.averageFps = 60.0 + i;
            b.width = 1920;
            b.height = 1080;
            b.fps = 60;
            b.codec = QStringLiteral("H.264");
            b.errors = {QStringLiteral("note")};
            s.benchmarkResults.append(b);
        }
        s.sanitize();
        QCOMPARE(s.benchmarkResults.size(), 30);
        QCOMPARE(s.benchmarkResults.first().id, QStringLiteral("5"));
        const AppSettings back = AppSettings::fromJson(s.toJson());
        QCOMPARE(back.benchmarkResults.size(), 30);
        QCOMPARE(back.benchmarkResults.last().averageFps, 94.0);
        QCOMPARE(back.benchmarkResults.last().errors, QStringList{QStringLiteral("note")});
    }

    void recommendationsCoverProblems()
    {
        PerformanceSnapshot s;
        s.recording = true;
        s.streaming = true;
        s.gpuAvailable = true;
        s.gpuPercent = 96;
        s.gpuEncoderPercent = 93;
        s.gpuMemoryUsedMb = 11500;
        s.gpuMemoryTotalMb = 12288;
        s.memoryPercent = 95;
        s.cpuPercent = 96;
        s.recordingFps = 30;
        s.recordingTargetFps = 60;
        s.recordingDroppedFrames = 12;
        s.recordingEncoderLag = 20;
        s.recordingEncodeMs = 25;
        s.recordingModeBitrate = true;
        s.recordingBitrateKbps = 12000;
        s.recordingWidth = 3840;
        s.recordingHeight = 2160;
        s.recordingFpsSetting = 60;
        s.captureRunning = true;
        s.captureFps = 30;
        s.captureLatencyMs = 70;
        s.networkStability = 55;
        s.streamingTargetKbps = 6000;
        s.streamingTargetFps = 60;
        s.streamingCaptureDroppedFrames = 4;
        s.diskFreeBytes = 1024LL * 1024 * 1024;
        s.audioRunning = false;
        s.recordingError = QStringLiteral("disk failure");
        s.vrActive = true;
        s.vrDroppedFrames = 3;
        s.vrWarnings << QStringLiteral("VR mirror stalled");
        const QVector<PerformanceRecommendation> recs = buildPerformanceRecommendations(s);
        QStringList codes;
        for (const auto &r : recs) codes << r.code;
        for (const QString &expected : {QStringLiteral("encoder_overloaded"), QStringLiteral("gpu_pressure"),
                                        QStringLiteral("system_memory"), QStringLiteral("cpu_pressure"),
                                        QStringLiteral("disk_space"), QStringLiteral("network_instability"),
                                        QStringLiteral("capture_drops"), QStringLiteral("stream_capture_drops"),
                                        QStringLiteral("audio_problem"), QStringLiteral("output_error"),
                                        QStringLiteral("vr_performance")}) {
            QVERIFY2(codes.contains(expected), qPrintable(expected));
        }
        // A healthy idle snapshot must not invent problems.
        PerformanceSnapshot quiet;
        quiet.audioRunning = true;
        quiet.diskFreeBytes = 200LL * 1024 * 1024 * 1024;
        quiet.diskWritable = true;
        quiet.gpuAvailable = true;
        quiet.gpuPercent = 15;
        quiet.gpuEncoderPercent = 0;
        quiet.gpuMemoryUsedMb = 1000;
        quiet.gpuMemoryTotalMb = 12288;
        quiet.cpuPercent = 10;
        quiet.memoryPercent = 40;
        QVERIFY(buildPerformanceRecommendations(quiet).isEmpty());
    }

    void autoOptimizationDecisionRespectsPermissions()
    {
        OptimizationSettings o;
        o.automatic = false;
        PerformanceSnapshot s;
        s.recording = true;
        s.recordingFpsSetting = 60;
        s.recordingFps = 25;
        s.recordingTargetFps = 60;
        s.recordingEncoderLag = 18;
        s.recordingModeBitrate = true;
        s.recordingBitrateKbps = 12000;
        s.recordingWidth = 3840;
        s.recordingHeight = 2160;
        QVERIFY(!chooseAutoOptimization(s, o).apply);

        o.automatic = true;
        o.allowBitrateReduction = false;
        o.allowFpsReduction = false;
        o.allowResolutionReduction = false;
        QVERIFY(!chooseAutoOptimization(s, o).apply);

        o.allowBitrateReduction = true;
        OptimizationDecision d = chooseAutoOptimization(s, o);
        QVERIFY(d.apply);
        QCOMPARE(d.kind, QStringLiteral("recording_bitrate"));
        QCOMPARE(d.intValue, 9600);

        o.allowBitrateReduction = false;
        o.allowFpsReduction = true;
        d = chooseAutoOptimization(s, o);
        QVERIFY(d.apply);
        QCOMPARE(d.kind, QStringLiteral("recording_fps"));
        QCOMPARE(d.intValue, 48);

        o.allowFpsReduction = false;
        o.allowResolutionReduction = true;
        d = chooseAutoOptimization(s, o);
        QVERIFY(d.apply);
        QCOMPARE(d.kind, QStringLiteral("recording_resolution"));
        QCOMPARE(d.intValue / 100000, 2560);
        QCOMPARE(d.intValue % 100000, 1440);

        // Live streaming network adaptation is only selected when streaming.
        PerformanceSnapshot net;
        net.recording = false;
        net.streaming = true;
        net.streamReconnecting = true;
        net.networkStability = 60;
        net.streamingTargetKbps = 6000;
        o.allowBitrateReduction = true;
        d = chooseAutoOptimization(net, o);
        QVERIFY(d.apply);
        QCOMPARE(d.kind, QStringLiteral("stream_bitrate_live"));
        QCOMPARE(d.intValue, 4800);
        // Never below the safe floor.
        net.streamingTargetKbps = 1300;
        d = chooseAutoOptimization(net, o);
        QCOMPARE(d.kind, QStringLiteral("stream_bitrate_live"));
        QCOMPARE(d.intValue, 1200);
        net.streamingTargetKbps = 1000;
        QVERIFY(!chooseAutoOptimization(net, o).apply);
    }
};

QTEST_MAIN(TestPhase7)
#include "tst_phase7.moc"
