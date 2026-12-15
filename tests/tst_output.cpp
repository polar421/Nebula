// SPDX-License-Identifier: GPL-3.0-or-later
#include "capture/CaptureEngine.h"
#include "capture/PortalScreencast.h"
#include "config/Config.h"
#include "core/Core.h"
#include "encode/HardwareCaps.h"
#include "output/OutputSupport.h"
#include "stream/StreamSupport.h"

#include <QSet>
#include <QtTest>

using namespace nb;

class TestOutput : public QObject {
    Q_OBJECT
private slots:
    void recordingProfilesAreIndependentAndComplete()
    {
        const QVector<VideoPreset> rec = builtInRecordingProfiles();
        QSet<QString> ids;
        for (const VideoPreset &p : rec) {
            ids.insert(p.id);
            QVERIFY(p.name.size() > 2);
            QVERIFY(p.video.width >= 1280);
            QVERIFY(p.video.fps >= 30);
        }
        QVERIFY(ids.contains(QStringLiteral("rec-4k120-hevc")));
        QVERIFY(ids.contains(QStringLiteral("rec-4k60-hevc")));
        QVERIFY(ids.contains(QStringLiteral("rec-1080p60")));
        QVERIFY(ids.contains(QStringLiteral("rec-small-file")));
        for (const VideoPreset &p : rec) {
            if (p.id == QStringLiteral("rec-4k120-hevc")) {
                QCOMPARE(p.video.width, 3840);
                QCOMPARE(p.video.height, 2160);
                QCOMPARE(p.video.fps, 120);
                QCOMPARE(p.video.codec, Codec::HEVC);
                QCOMPARE(p.video.mode, BitrateMode::Quality);
            }
        }
    }

    void streamingProfilesExist()
    {
        const QVector<VideoPreset> st = builtInStreamPresets();
        QSet<QString> ids;
        for (const VideoPreset &p : st)
            ids.insert(p.id);
        QVERIFY(ids.contains(QStringLiteral("stream-youtube-1080p60")));
        QVERIFY(ids.contains(QStringLiteral("stream-youtube-1440p60")));
        QVERIFY(ids.contains(QStringLiteral("stream-twitch-1080p60")));
        QVERIFY(ids.contains(QStringLiteral("stream-low-bandwidth")));
    }

    void combinedProfileHasSeparateAudioAndVideo()
    {
        const CombinedProfile *p = findCombinedProfile(QStringLiteral("VR Recording + YouTube Streaming"));
        QVERIFY(p != nullptr);
        QCOMPARE(p->id, QStringLiteral("vr-youtube-streaming"));
        QCOMPARE(p->recordingProfileId, QStringLiteral("rec-4k120-hevc"));
        QCOMPARE(p->streamingProfileId, QStringLiteral("stream-youtube-1440p60"));
        QVERIFY(p->configureAudio);
        QVERIFY(p->recordingAppsIncluded.contains(QStringLiteral("Roblox")));
        QVERIFY(p->recordingAppsIncluded.contains(QStringLiteral("Discord")));
        QVERIFY(!p->streamingAppsIncluded.contains(QStringLiteral("Discord")));
        QVERIFY(p->streamingAppsExcluded.contains(QStringLiteral("Discord")));
        QCOMPARE(findCombinedProfile(QStringLiteral("vr-youtube-streaming")), p);

        AudioProfile rec;
        applyOutputAudioAppRules(rec, p->recordingAppsIncluded, p->recordingAppsExcluded);
        QCOMPARE(rec.appMode, AppRoutingMode::ExcludeSelected);
        auto enabledFor = [](const AudioProfile &a, const QString &name) {
            for (const AppSelection &s : a.apps)
                if (s.appName == name)
                    return s.enabled;
            return false;
        };
        QVERIFY(enabledFor(rec, QStringLiteral("Roblox")));
        QVERIFY(enabledFor(rec, QStringLiteral("Discord")));
        QVERIFY(!enabledFor(rec, QStringLiteral("Browser")));
        AudioProfile stream;
        applyOutputAudioAppRules(stream, p->streamingAppsIncluded, p->streamingAppsExcluded);
        QVERIFY(enabledFor(stream, QStringLiteral("Roblox")));
        QVERIFY(!enabledFor(stream, QStringLiteral("Discord")));
        QVERIFY(!enabledFor(stream, QStringLiteral("Browser")));
    }

    void overlayHasIndependentStreamingShortcut()
    {
        AppSettings s = AppSettings::defaults();
        QCOMPARE(s.overlay.toggleStreaming, QStringLiteral("Meta+Shift+F11"));
        s.overlay.toggleStreaming = QStringLiteral("Meta+Shift+F12");
        const AppSettings back = AppSettings::fromJson(s.toJson());
        QCOMPARE(back.overlay.toggleStreaming, QStringLiteral("Meta+Shift+F12"));
        QVERIFY(back.overlay.toggleRecording != back.overlay.toggleStreaming);
    }

    void recordingValidationAndQualityBitrate()
    {
        HardwareCaps caps;
        caps.nvencH264 = caps.nvencHevc = caps.nvencHevc10 = caps.nvencHevc4k120 = true;
        caps.x264 = caps.x265 = caps.x265TenBit = true;

        VideoSettings v;
        v.width = 3840;
        v.height = 2160;
        v.fps = 120;
        v.codec = Codec::HEVC;
        v.mode = BitrateMode::Quality;
        v.bitrateKbps = 0; // quality preset uses quality, not a fixed bitrate
        v.encoder = EncoderPreference::Hardware;
        QString err;
        QVERIFY2(validateRecordingVideo(v, caps, &err), qPrintable(err));

        VideoSettings tooWide = v;
        tooWide.width = 7680;
        tooWide.height = 4320;
        tooWide.fps = 240;
        QVERIFY(!validateRecordingVideo(tooWide, caps, &err));
        QVERIFY(!err.isEmpty());

        VideoSettings h264Bad = v;
        h264Bad.codec = Codec::H264;
        QVERIFY(!validateRecordingVideo(h264Bad, caps, &err));

        caps.nvencHevc4k120 = false;
        QVERIFY(!validateRecordingVideo(v, caps, &err));
        QVERIFY(err.contains(QStringLiteral("4K 120")));
    }

    void assessmentSeparatesOutputsAndWarns()
    {
        HardwareCaps caps;
        caps.nvencH264 = caps.nvencHevc = caps.nvencHevc10 = caps.nvencHevc4k120 = true;
        caps.x264 = caps.x265 = caps.x265TenBit = true;
        caps.gpuName = QStringLiteral("Test GPU");

        AppSettings s = AppSettings::defaults();
        s.recordingVideo = {};
        s.recordingVideo.width = 3840;
        s.recordingVideo.height = 2160;
        s.recordingVideo.fps = 120;
        s.recordingVideo.codec = Codec::HEVC;
        s.recordingVideo.mode = BitrateMode::Quality;
        s.recordingVideo.bitrateKbps = 0;
        s.recordingVideo.encoder = EncoderPreference::Hardware;
        s.streamingVideo = {};
        s.streamingVideo.width = 1920;
        s.streamingVideo.height = 1080;
        s.streamingVideo.fps = 60;
        s.streamingVideo.codec = Codec::H264;
        s.streamingVideo.mode = BitrateMode::Cbr;
        s.streamingVideo.bitrateKbps = 12000;
        s.streamingVideo.encoder = EncoderPreference::Hardware;
        StreamDestination d;
        d.id = QStringLiteral("custom");
        d.name = QStringLiteral("Custom");
        d.provider = StreamProvider::Custom;
        d.serverUrl = QStringLiteral("rtmp://127.0.0.1/live");
        d.streamKey = QStringLiteral("test-key");
        s.stream.destinations = {d};
        s.stream.activeDestinationId = d.id;
        s.stream.provider = StreamProvider::Custom;
        s.stream.serverUrl = d.serverUrl;
        s.stream.streamKey = d.streamKey;

        const OutputAssessment a = assessOutputs(s, caps, 500LL * 1024 * 1024 * 1024, false);
        QVERIFY2(a.recordingSupported, qPrintable(a.recordingError));
        QVERIFY2(a.streamingSupported, qPrintable(a.streamingError));
        QVERIFY(a.supported());
        QVERIFY(a.recordingPixelsPerSecond > a.streamingPixelsPerSecond);
        QVERIFY(!a.limitations.isEmpty());

        // Low disk space blocks only recording, never streaming.
        const OutputAssessment low = assessOutputs(s, caps, 1024 * 1024, false);
        QVERIFY(!low.recordingSupported);
        QVERIFY(low.streamingSupported);
        QVERIFY(!low.recordingError.isEmpty());
        QVERIFY(!low.supported());

        // An invalid streaming resolution is reported independently.
        AppSettings bad = s;
        bad.streamingVideo.width = 7680;
        bad.streamingVideo.height = 4320;
        bad.streamingVideo.codec = Codec::H264;
        const OutputAssessment sb = assessOutputs(bad, caps, 500LL * 1024 * 1024 * 1024, false);
        QVERIFY(sb.recordingSupported);
        QVERIFY(!sb.streamingSupported);
        QVERIFY(!sb.streamingError.isEmpty());
    }

    void cursorCaptureOption()
    {
        SourceSettings desktop;
        desktop.kind = CaptureKind::Desktop;
        SourceSettings window;
        window.kind = CaptureKind::Window;
        SourceSettings vr;
        vr.kind = CaptureKind::VrMirror;
        SourceSettings node;
        node.kind = CaptureKind::PipeWireNode;
        QVERIFY(CaptureEngine::portalCursorEnabled(desktop, true));
        QVERIFY(!CaptureEngine::portalCursorEnabled(desktop, false));
        QVERIFY(CaptureEngine::portalCursorEnabled(window, true));
        QVERIFY(!CaptureEngine::portalCursorEnabled(window, false));
        QVERIFY(CaptureEngine::portalCursorEnabled(vr, true));
        QVERIFY(!CaptureEngine::portalCursorEnabled(vr, false));
        QCOMPARE(PortalScreencast::cursorModeOption(true), 2u);
        QCOMPARE(PortalScreencast::cursorModeOption(false), 1u);
        Q_UNUSED(node);
    }

    void errorClassification()
    {
        QCOMPARE(classifyRecordingError(QStringLiteral("No space left for recording")), QStringLiteral("disk"));
        QCOMPARE(classifyRecordingError(QStringLiteral("NVENC encoder initialization failed")), QStringLiteral("encoder"));
        QCOMPARE(classifyRecordingError(QStringLiteral("Capture source failed: portal")), QStringLiteral("capture"));
        QCOMPARE(classifyRecordingError(QStringLiteral("Write failed: read-only file system")), QStringLiteral("storage"));
    }
};

QTEST_MAIN(TestOutput)
#include "tst_output.moc"
