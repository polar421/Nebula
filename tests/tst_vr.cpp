// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 6 unit tests: VR settings/profiles, runtime and WiVRn state handling
// through the documented test-state hook, mirror classification and signals.
#include "config/Config.h"
#include "vr/VrManager.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace nb;

namespace {

QJsonObject baseState()
{
    QJsonObject wivrn;
    wivrn[QStringLiteral("installed")] = true;
    wivrn[QStringLiteral("server_running")] = true;
    wivrn[QStringLiteral("headset_connected")] = false;
    wivrn[QStringLiteral("session_running")] = false;
    wivrn[QStringLiteral("system_name")] = QStringLiteral("Meta Quest 3");
    wivrn[QStringLiteral("headset_name")] = QStringLiteral("Oculus Quest 3S");
    wivrn[QStringLiteral("version")] = QStringLiteral("26.11");
    wivrn[QStringLiteral("bitrate")] = 50000000;
    wivrn[QStringLiteral("refresh_rate")] = 90.0;
    wivrn[QStringLiteral("available_refresh_rates")] = QJsonArray{72, 80, 90, 120};
    wivrn[QStringLiteral("supported_codecs")] = QStringLiteral("h265");
    wivrn[QStringLiteral("encoder")] = QStringLiteral("nvenc");

    QJsonObject ox;
    ox[QStringLiteral("name")] = QStringLiteral("WiVRn");
    ox[QStringLiteral("active_runtime")] = QStringLiteral("/tmp/active_runtime.json");
    ox[QStringLiteral("library_path")] = QStringLiteral("/tmp/libopenxr_wivrn.so");
    ox[QStringLiteral("source")] = QStringLiteral("user config");
    ox[QStringLiteral("loader_available")] = true;
    ox[QStringLiteral("runtimes")] = QJsonArray{
        QJsonObject{{QStringLiteral("name"), QStringLiteral("WiVRn")},
                    {QStringLiteral("library_path"), ox.value(QStringLiteral("library_path"))},
                    {QStringLiteral("available"), true}, {QStringLiteral("active"), true}},
        QJsonObject{{QStringLiteral("name"), QStringLiteral("Monado")},
                    {QStringLiteral("library_path"), QStringLiteral("/opt/monado/libopenxr_monado.so")},
                    {QStringLiteral("available"), false}, {QStringLiteral("active"), false}}};

    QJsonObject ov;
    ov[QStringLiteral("config_found")] = true;
    ov[QStringLiteral("available")] = true;
    ov[QStringLiteral("xrizer")] = true;
    ov[QStringLiteral("opencomposite")] = false;
    ov[QStringLiteral("steamvr")] = false;
    ov[QStringLiteral("runtime_path")] = QStringLiteral("/opt/xrizer");
    ov[QStringLiteral("config_path")] = QStringLiteral("/home/user/.config/openvr/openvrpaths.vrpath");

    QJsonObject root;
    root[QStringLiteral("wivrn")] = wivrn;
    root[QStringLiteral("openxr")] = ox;
    root[QStringLiteral("openvr")] = ov;
    root[QStringLiteral("apps")] = QJsonArray{};
    root[QStringLiteral("windows")] = QJsonArray{};
    return root;
}

QJsonObject robloxApp()
{
    return QJsonObject{{QStringLiteral("name"), QStringLiteral("Roblox")},
                       {QStringLiteral("process"), QStringLiteral("RobloxPlayer")},
                       {QStringLiteral("exe"), QStringLiteral("/opt/roblox/RobloxPlayer")},
                       {QStringLiteral("api"), QStringLiteral("OpenXR")},
                       {QStringLiteral("runtime"), QStringLiteral("WiVRn")},
                       {QStringLiteral("pid"), 4242}};
}

QJsonObject robloxWindow(bool minimized = false)
{
    return QJsonObject{{QStringLiteral("id"), QStringLiteral("win-1")},
                       {QStringLiteral("caption"), QStringLiteral("Roblox")},
                       {QStringLiteral("resource_class"), QStringLiteral("RobloxPlayer")},
                       {QStringLiteral("pid"), 4242},
                       {QStringLiteral("x"), 30},
                       {QStringLiteral("y"), 40},
                       {QStringLiteral("width"), 1920},
                       {QStringLiteral("height"), 1080},
                       {QStringLiteral("minimized"), minimized}};
}

void writeState(const QString &path, const QJsonObject &obj)
{
    QFile f(path);
    QVERIFY2(f.open(QIODevice::WriteOnly | QIODevice::Truncate), qPrintable(path));
    f.write(QJsonDocument(obj).toJson());
    f.close();
}

} // namespace

class TestVr : public QObject {
    Q_OBJECT
private slots:
    void builtInVrProfilesAndLookup()
    {
        const QVector<VrProfile> builtins = builtInVrProfiles();
        QCOMPARE(builtins.size(), 4);
        QSet<QString> ids;
        for (const VrProfile &p : builtins) {
            ids.insert(p.id);
            QVERIFY(p.builtin);
            QCOMPARE(p.captureMode, QStringLiteral("mirror"));
            QVERIFY(p.video.fps >= 60);
        }
        QVERIFY(ids.contains(QStringLiteral("vr-1080p60-h264")));
        QVERIFY(ids.contains(QStringLiteral("vr-1440p60-hevc")));
        QVERIFY(ids.contains(QStringLiteral("vr-4k60-hevc")));
        QVERIFY(ids.contains(QStringLiteral("vr-4k120-hevc")));
        const VrProfile *def = findVrProfile({}, QStringLiteral("vr-1440p60-hevc"));
        QVERIFY(def != nullptr);
        QCOMPARE(def->video.width, 2560);
        QCOMPARE(def->video.height, 1440);
        QCOMPARE(def->video.codec, Codec::HEVC);
        const VrProfile *top = findVrProfile({}, QStringLiteral("VR 4K120 HEVC"));
        QVERIFY(top != nullptr);
        QCOMPARE(top->video.width, 3840);
        QCOMPARE(top->video.fps, 120);
        QCOMPARE(top->video.codec, Codec::HEVC);
        QVERIFY(findVrProfile({}, QStringLiteral("does-not-exist")) == nullptr);

        VrProfile custom;
        custom.id = QStringLiteral("vr-custom-roblox");
        custom.name = QStringLiteral("Roblox VR 4K120");
        custom.application = QStringLiteral("Roblox");
        custom.builtin = false;
        custom.video = top->video;
        QVector<VrProfile> customList{custom};
        const VrProfile *found = findVrProfile(customList, QStringLiteral("roblox vr 4k120"));
        QVERIFY(found != nullptr);
        QCOMPARE(found->id, custom.id);
    }

    void settingsRoundTripAndSanitize()
    {
        AppSettings s;
        s.vr.enabled = true;
        s.vr.autoSwitch = false;
        s.vr.profileName = QStringLiteral("Roblox VR 4K120");
        s.vr.video.width = 3840;
        s.vr.video.height = 2160;
        s.vr.video.fps = 120;
        s.vr.video.codec = Codec::HEVC;
        s.vr.video.mode = BitrateMode::Quality;
        s.vr.video.cropLeft = 12;
        s.vr.video.cropTop = 6;
        s.vr.video.cropRight = 10;
        s.vr.video.cropBottom = 4;
        s.vr.video.aspectRatio = QStringLiteral("16:9");
        s.vr.video.recordCursor = true;
        s.vr.captureMode = QStringLiteral("mirror");
        s.vr.activeProfileId = QStringLiteral("vr-custom-roblox");
        s.vr.stopOnSessionEnd = false;
        s.vr.autoRecoverCapture = false;
        s.vr.sourceConfigured = true;
        s.vr.windowId = QStringLiteral("win-1");
        s.vr.windowClass = QStringLiteral("RobloxPlayer");
        s.vr.windowPid = 4242;
        s.vr.sourceWidth = 1920;
        s.vr.sourceHeight = 1080;
        s.vr.mirror.kind = CaptureKind::VrMirror;
        s.vr.mirror.label = QStringLiteral("Roblox");
        s.vr.gameAudioRecording = true;
        s.vr.gameAudioStreaming = false;
        s.vr.headsetMicRecording = true;
        s.vr.headsetMicStreaming = false;
        s.vr.virtualSpeakerRecording = false;
        s.vr.virtualSpeakerStreaming = true;
        s.recordingAudio.extraMics = QStringList{QStringLiteral("wivrn_mic"), QStringLiteral("usb_mic")};

        VrProfile p;
        p.id = QStringLiteral("vr-custom-roblox");
        p.name = QStringLiteral("Roblox VR 4K120");
        p.application = QStringLiteral("Roblox");
        p.video = s.vr.video;
        p.source.kind = CaptureKind::VrMirror;
        p.source.label = QStringLiteral("Roblox");
        p.hasSource = true;
        s.vr.profiles = {p};

        const AppSettings restored = AppSettings::fromJson(s.toJson());
        QVERIFY(restored.vr.enabled);
        QVERIFY(!restored.vr.autoSwitch);
        QCOMPARE(restored.vr.profileName, QStringLiteral("Roblox VR 4K120"));
        QCOMPARE(restored.vr.video.width, 3840);
        QCOMPARE(restored.vr.video.height, 2160);
        QCOMPARE(restored.vr.video.fps, 120);
        QCOMPARE(restored.vr.video.codec, Codec::HEVC);
        QCOMPARE(restored.vr.video.cropLeft, 12);
        QCOMPARE(restored.vr.video.cropTop, 6);
        QCOMPARE(restored.vr.video.cropRight, 10);
        QCOMPARE(restored.vr.video.cropBottom, 4);
        QCOMPARE(restored.vr.video.aspectRatio, QStringLiteral("16:9"));
        QVERIFY(restored.vr.video.recordCursor);
        QCOMPARE(restored.vr.captureMode, QStringLiteral("mirror"));
        QCOMPARE(restored.vr.activeProfileId, QStringLiteral("vr-custom-roblox"));
        QVERIFY(!restored.vr.stopOnSessionEnd);
        QVERIFY(!restored.vr.autoRecoverCapture);
        QVERIFY(restored.vr.sourceConfigured);
        QCOMPARE(restored.vr.windowId, QStringLiteral("win-1"));
        QCOMPARE(restored.vr.windowClass, QStringLiteral("RobloxPlayer"));
        QCOMPARE(restored.vr.windowPid, 4242);
        QCOMPARE(restored.vr.sourceWidth, 1920);
        QCOMPARE(restored.vr.sourceHeight, 1080);
        QCOMPARE(restored.vr.mirror.kind, CaptureKind::VrMirror);
        QVERIFY(restored.vr.gameAudioRecording);
        QVERIFY(!restored.vr.gameAudioStreaming);
        QVERIFY(restored.vr.headsetMicRecording);
        QVERIFY(!restored.vr.headsetMicStreaming);
        QVERIFY(!restored.vr.virtualSpeakerRecording);
        QVERIFY(restored.vr.virtualSpeakerStreaming);
        QCOMPARE(restored.recordingAudio.extraMics,
                 QStringList({QStringLiteral("wivrn_mic"), QStringLiteral("usb_mic")}));
        QCOMPARE(restored.vr.profiles.size(), 1);
        QCOMPARE(restored.vr.profiles.first().id, QStringLiteral("vr-custom-roblox"));
        QCOMPARE(restored.vr.profiles.first().application, QStringLiteral("Roblox"));
        QVERIFY(restored.vr.profiles.first().hasSource);

        // Out-of-range values must be clamped or reset when settings are loaded.
        QJsonObject bad = s.toJson();
        QJsonObject vr = bad.value(QStringLiteral("vr")).toObject();
        QJsonObject video = vr.value(QStringLiteral("video")).toObject();
        video[QStringLiteral("crop_left")] = 90;
        video[QStringLiteral("crop_right")] = 90;
        video[QStringLiteral("crop_top")] = -5;
        video[QStringLiteral("crop_bottom")] = 80;
        video[QStringLiteral("aspect_ratio")] = QStringLiteral("not-a-ratio");
        vr[QStringLiteral("video")] = video;
        bad[QStringLiteral("vr")] = vr;
        QJsonObject audio = bad.value(QStringLiteral("recording_audio")).toObject();
        audio[QStringLiteral("extra_mics")] = QJsonArray{
            QStringLiteral("  wivrn mic  "), QStringLiteral("wivrn mic"), QString(), QStringLiteral("other")};
        bad[QStringLiteral("recording_audio")] = audio;
        const AppSettings fixed = AppSettings::fromJson(bad);
        QCOMPARE(fixed.vr.video.cropLeft, 45);
        QCOMPARE(fixed.vr.video.cropRight, 45);
        QCOMPARE(fixed.vr.video.cropTop, 0);
        QCOMPARE(fixed.vr.video.cropBottom, 45);
        QCOMPARE(fixed.vr.video.aspectRatio, QStringLiteral("source"));
        QCOMPARE(fixed.recordingAudio.extraMics,
                 QStringList({QStringLiteral("wivrn mic"), QStringLiteral("other")}));
    }

    void runtimeAndWivrnDetection()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString statePath = dir.filePath(QStringLiteral("state.json"));
        writeState(statePath, baseState());
        qputenv("NEBULA_TEST_VR_STATE_FILE", statePath.toUtf8());

        VrManager mgr;
        QVERIFY(mgr.status().simulated);
        QVERIFY(mgr.status().wivrnInfo.installed);
        QVERIFY(mgr.status().wivrnInfo.serverRunning);
        QVERIFY(mgr.status().wivrnInfo.serviceRegistered);
        QVERIFY(!mgr.status().wivrnInfo.headsetConnected);
        QVERIFY(!mgr.status().wivrnInfo.sessionRunning);
        QCOMPARE(mgr.status().runtimeName, QStringLiteral("WiVRn"));
        QVERIFY(mgr.status().openxrLoaderAvailable);
        QCOMPARE(mgr.status().runtimes.size(), 2);
        QCOMPARE(mgr.status().runtimes.first().name, QStringLiteral("WiVRn"));
        QVERIFY(mgr.status().runtimes.first().available);
        QVERIFY(mgr.status().runtimes.first().active);
        QVERIFY(!mgr.status().runtimes.at(1).available);
        QVERIFY(mgr.status().openvr.configFound);
        QVERIFY(mgr.status().openvr.xrizer);
        QVERIFY(!mgr.status().openvr.openComposite);
        QVERIFY(!mgr.status().openvr.steamvr);
        QVERIFY(!mgr.status().active);
        QVERIFY(!mgr.eyeBufferSupported());
        QVERIFY(mgr.eyeBufferNote().contains(QStringLiteral("unsupported"), Qt::CaseInsensitive));
        QVERIFY(mgr.status().eyeBufferStatus == QStringLiteral("unsupported"));
        QVERIFY(mgr.primaryMirrorWindow().id.isEmpty());
        QVERIFY(mgr.suggestedMirror().kind == CaptureKind::VrMirror);

        qunsetenv("NEBULA_TEST_VR_STATE_FILE");
    }

    void sessionTransitionSignalsAndMirror()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString statePath = dir.filePath(QStringLiteral("state.json"));
        QJsonObject disconnected = baseState();
        writeState(statePath, disconnected);
        qputenv("NEBULA_TEST_VR_STATE_FILE", statePath.toUtf8());

        VrManager mgr;
        QSignalSpy headsetSpy(&mgr, &VrManager::headsetChanged);
        QSignalSpy sessionSpy(&mgr, &VrManager::sessionChanged);
        QSignalSpy startedSpy(&mgr, &VrManager::appStarted);
        QSignalSpy stoppedSpy(&mgr, &VrManager::appStopped);

        QJsonObject active = disconnected;
        QJsonObject w = active.value(QStringLiteral("wivrn")).toObject();
        w[QStringLiteral("headset_connected")] = true;
        w[QStringLiteral("session_running")] = true;
        active[QStringLiteral("wivrn")] = w;
        active[QStringLiteral("apps")] = QJsonArray{robloxApp()};
        active[QStringLiteral("windows")] = QJsonArray{robloxWindow()};
        active[QStringLiteral("app_fps")] = 88.5;
        writeState(statePath, active);
        mgr.refresh();

        QVERIFY(mgr.status().wivrnInfo.headsetConnected);
        QVERIFY(mgr.status().wivrnInfo.sessionRunning);
        QVERIFY(mgr.status().active);
        QVERIFY(mgr.headsetConnected());
        QVERIFY(mgr.sessionRunning());
        QCOMPARE(mgr.status().app.name, QStringLiteral("Roblox"));
        QCOMPARE(mgr.status().app.process, QStringLiteral("RobloxPlayer"));
        QCOMPARE(mgr.status().app.pid, 4242);
        QCOMPARE(mgr.status().app.runtime, QStringLiteral("WiVRn"));
        QCOMPARE(mgr.status().apps.size(), 1);
        QCOMPARE(mgr.status().windows.size(), 1);
        QVERIFY(mgr.status().windows.first().vrCandidate);
        QVERIFY(mgr.status().windows.first().mirrorCandidate);
        QCOMPARE(mgr.status().windows.first().appName, QStringLiteral("Roblox"));
        QVERIFY(mgr.status().appFpsAvailable);
        QCOMPARE(mgr.status().appFps, 88.5);
        QCOMPARE(mgr.primaryMirrorWindow().id, QStringLiteral("win-1"));
        const SourceSettings mirror = mgr.suggestedMirror();
        QCOMPARE(mirror.kind, CaptureKind::VrMirror);
        QCOMPARE(mirror.label, QStringLiteral("Roblox"));
        QVERIFY(headsetSpy.count() >= 1);
        QVERIFY(sessionSpy.count() >= 1);
        QCOMPARE(startedSpy.count(), 1);
        QCOMPARE(startedSpy.first().at(0).toString(), QStringLiteral("Roblox"));
        QCOMPARE(startedSpy.first().at(1).toInt(), 4242);
        QVERIFY(mgr.statusText().contains(QStringLiteral("WiVRn")));

        // Minimized windows are VR candidates but not usable mirrors.
        active[QStringLiteral("windows")] = QJsonArray{robloxWindow(true)};
        writeState(statePath, active);
        mgr.refresh();
        QVERIFY(mgr.status().windows.first().vrCandidate);
        QVERIFY(!mgr.status().windows.first().mirrorCandidate);
        QVERIFY(mgr.status().windows.first().minimized);
        // The minimized window is still reported as the known candidate so the
        // UI can name it, but it is not a usable mirror until restored.
        QCOMPARE(mgr.primaryMirrorWindow().id, QStringLiteral("win-1"));

        // Window missing while the app still runs: no mirror is suggested.
        active[QStringLiteral("windows")] = QJsonArray{};
        writeState(statePath, active);
        mgr.refresh();
        QVERIFY(mgr.primaryMirrorWindow().id.isEmpty());
        QVERIFY(mgr.status().mirrorNote.contains(QStringLiteral("mirror window"), Qt::CaseInsensitive));

        // Headset disconnect ends the session and the app.
        QJsonObject ended = baseState();
        writeState(statePath, ended);
        mgr.refresh();
        QVERIFY(!mgr.status().wivrnInfo.headsetConnected);
        QVERIFY(!mgr.status().wivrnInfo.sessionRunning);
        QVERIFY(!mgr.status().active);
        QVERIFY(mgr.status().apps.isEmpty());
        QVERIFY(mgr.status().app.name.isEmpty());
        QCOMPARE(stoppedSpy.count(), 1);
        QCOMPARE(stoppedSpy.first().at(0).toString(), QStringLiteral("Roblox"));
        QVERIFY(headsetSpy.last().at(0).toBool() == false);

        // WiVRn server stop while no headset is connected.
        QJsonObject stopped = ended;
        QJsonObject w2 = stopped.value(QStringLiteral("wivrn")).toObject();
        w2[QStringLiteral("server_running")] = false;
        stopped[QStringLiteral("wivrn")] = w2;
        writeState(statePath, stopped);
        mgr.refresh();
        QVERIFY(mgr.status().wivrnInfo.installed);
        QVERIFY(!mgr.status().wivrnInfo.serverRunning);
        QVERIFY(!mgr.status().runtimeRunning);

        qunsetenv("NEBULA_TEST_VR_STATE_FILE");
    }
};

QTEST_GUILESS_MAIN(TestVr)
#include "tst_vr.moc"
