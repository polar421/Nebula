// SPDX-License-Identifier: GPL-3.0-or-later
// Routing rules that make recording and streaming mixes independent.
#include "app/Models.h"
#include "audio/AudioEngine.h"
#include "audio/MicProcessor.h"
#include "config/Config.h"
#include "encode/AudioEncoder.h"

extern "C" {
#include <libavcodec/avcodec.h>
}

#include <QJsonArray>
#include <QJsonObject>
#include <QtTest>

#include <cmath>
#include <vector>

using namespace nb;

class TestAudio : public QObject {
    Q_OBJECT
private slots:
    // The table from the brief: Roblox on/on, Discord on/off, Browser off/off.
    void independentSelections()
    {
        AudioProfile rec;
        AudioProfile stream;

        setAppSelection(rec, QStringLiteral("Roblox"), QStringLiteral("roblox.0"), QStringLiteral("Roblox"), true, 1.0);
        setAppSelection(stream, QStringLiteral("Roblox"), QStringLiteral("roblox.0"), QStringLiteral("Roblox"), true, 1.0);

        setAppSelection(rec, QStringLiteral("Discord"), QStringLiteral("discord.0"), QStringLiteral("Discord"), true, 1.0);
        setAppSelection(stream, QStringLiteral("Discord"), QStringLiteral("discord.0"), QStringLiteral("Discord"), false, 1.0);

        setAppSelection(rec, QStringLiteral("Browser"), QStringLiteral("browser.0"), QStringLiteral("Browser"), false, 1.0);
        setAppSelection(stream, QStringLiteral("Browser"), QStringLiteral("browser.0"), QStringLiteral("Browser"), false, 1.0);

        QVERIFY(appIncludedInProfile(rec, QStringLiteral("Roblox"), QStringLiteral("roblox.0")));
        QVERIFY(appIncludedInProfile(stream, QStringLiteral("Roblox"), QStringLiteral("roblox.0")));
        QVERIFY(appIncludedInProfile(rec, QStringLiteral("Discord"), QStringLiteral("discord.0")));
        QVERIFY(!appIncludedInProfile(stream, QStringLiteral("Discord"), QStringLiteral("discord.0")));
        QVERIFY(!appIncludedInProfile(rec, QStringLiteral("Browser"), QStringLiteral("browser.0")));
        QVERIFY(!appIncludedInProfile(stream, QStringLiteral("Browser"), QStringLiteral("browser.0")));

        QCOMPARE(rec.apps.size(), 3);
        QCOMPARE(stream.apps.size(), 3);
    }

    void defaultsFollowProfileSetting()
    {
        AudioProfile rec;
        rec.appsFollowDefault = true;
        AudioProfile stream;
        stream.appsFollowDefault = false;
        QVERIFY(appIncludedInProfile(rec, QStringLiteral("Game"), QStringLiteral("game.0")));
        QVERIFY(!appIncludedInProfile(stream, QStringLiteral("Game"), QStringLiteral("game.0")));
    }

    void volumesArePerProfile()
    {
        AudioProfile rec;
        AudioProfile stream;
        setAppSelection(rec, QStringLiteral("Game"), QStringLiteral("game.0"), QStringLiteral("Game"), true, 0.25);
        setAppSelection(stream, QStringLiteral("Game"), QStringLiteral("game.0"), QStringLiteral("Game"), true, 1.25);

        double recVol = 0.0;
        double streamVol = 0.0;
        QVERIFY(appIncludedInProfile(rec, QStringLiteral("Game"), QStringLiteral("game.0"), &recVol));
        QVERIFY(appIncludedInProfile(stream, QStringLiteral("Game"), QStringLiteral("game.0"), &streamVol));
        QCOMPARE(recVol, 0.25);
        QCOMPARE(streamVol, 1.25);
    }

    void newNodeOfSameAppReusesSelection()
    {
        AudioProfile rec;
        setAppSelection(rec, QStringLiteral("Discord"), QStringLiteral("discord.0"), QStringLiteral("Discord"), false, 0.8);
        // A restarted app gets a new node name but must keep the saved choice.
        const AppSelection *found = findAppSelection(rec, QStringLiteral("Discord"), QStringLiteral("discord.7"));
        QVERIFY(found != nullptr);
        QVERIFY(!found->enabled);
        QCOMPARE(found->volume, 0.8);
    }

    void trackDataModelMatchesUi()
    {
        AudioProfile profile;
        AudioProfileObject object(&profile, true, [] {});
        QCOMPARE(object.trackCount(), 2);

        object.setTrackCount(3);
        object.setTrack(2, QStringLiteral("mic"), false);
        QCOMPARE(profile.trackCount, 3);
        QVERIFY(!profile.tracks.at(2).mic);
        QVERIFY(!object.trackEnabled(2, QStringLiteral("mic")));
        QCOMPARE(object.tracks().size(), 3);
        QCOMPARE(object.trackLabel(0), QStringLiteral("Desktop + Mic + Apps"));

        object.setTrackCount(9); // the object clamps to the four supported tracks
        QCOMPARE(object.trackCount(), 4);
    }

    // Two buses fed the same samples with different gains must stay independent.
    void busesAreIndependent()
    {
        AudioBus quiet(2048);
        AudioBus loud(2048);
        QVector<float> samples(200 * 2);
        for (int i = 0; i < samples.size(); ++i)
            samples[i] = (i % 2 == 0) ? 0.5f : -0.5f;

        quiet.push(samples.constData(), 200, 0.5f);
        loud.push(samples.constData(), 200, 1.0f);
        QCOMPARE(quiet.available(), 200);
        QCOMPARE(loud.available(), 200);

        float a[200 * 2];
        float b[200 * 2];
        QCOMPARE(quiet.pop(a, 200), 200);
        QCOMPARE(loud.pop(b, 200), 200);
        QCOMPARE(a[0], 0.25f);
        QCOMPARE(b[0], 0.5f);
        QVERIFY(quiet.level() > 0.0f);
    }

    void sinkWalkFollowsEffectChain()
    {
        const QHash<uint, bool> sinks{{10, false}, {11, true}, {12, false}, {13, false}, {14, true}};
        const QHash<uint, QVector<uint>> outs{
            {10, {11}}, {11, {12, 12}}, {12, {13, 13}}, {13, {14, 14}}};
        // App 10 plays into the virtual sink 11, which an effect processes
        // through 12 and 13 into the real sink 14.
        QCOMPARE(deepestSinkNode(10, sinks, outs), 14u);
    }

    void sinkWalkPicksDeepestSink()
    {
        const QHash<uint, bool> sinks{{40, false}, {41, true}, {42, false}, {43, true}};
        const QHash<uint, QVector<uint>> outs{{40, {41, 42}}, {42, {43}}};
        // 41 is a sink on a short branch, 43 is the real output of the chain.
        QCOMPARE(deepestSinkNode(40, sinks, outs), 43u);
    }

    void sinkWalkStopsAtDirectSink()
    {
        const QHash<uint, bool> sinks{{20, false}, {21, true}};
        const QHash<uint, QVector<uint>> outs{{20, {21}}};
        QCOMPARE(deepestSinkNode(20, sinks, outs), 21u);
    }

    void sinkWalkSurvivesOneLinkRemoval()
    {
        const QHash<uint, bool> sinks{{30, false}, {31, true}};
        QHash<uint, QVector<uint>> outs{{30, {31, 31}}}; // two links for stereo
        QCOMPARE(deepestSinkNode(30, sinks, outs), 31u);
        outs[30].removeOne(31); // one stereo link went away
        QCOMPARE(deepestSinkNode(30, sinks, outs), 31u);
    }

    void busSurvivesOverflow()
    {
        AudioBus bus(100);
        QVector<float> samples(500 * 2, 0.1f);
        bus.push(samples.constData(), 500, 1.0f);
        QVERIFY(bus.available() <= 100);
        float out[100 * 2];
        const int got = bus.pop(out, 100);
        QVERIFY(got > 0);
        QVERIFY(got <= 100);
    }

    void routingModesAreIndependent()
    {
        AudioProfile rec;
        rec.appMode = AppRoutingMode::IncludeSelected;
        rec.appsFollowDefault = false;
        AudioProfile stream;
        stream.appMode = AppRoutingMode::ExcludeSelected;
        stream.appsFollowDefault = true;
        setAppSelection(rec, QStringLiteral("Roblox"), QStringLiteral("roblox"), QStringLiteral("Roblox"), true, 1.0);
        setAppSelection(rec, QStringLiteral("Discord"), QStringLiteral("discord"), QStringLiteral("Discord"), false, 1.0);
        setAppSelection(stream, QStringLiteral("Discord"), QStringLiteral("discord"), QStringLiteral("Discord"), false, 1.0);

        QVERIFY(appIncludedInProfile(rec, QStringLiteral("Roblox"), QStringLiteral("roblox")));
        QVERIFY(!appIncludedInProfile(rec, QStringLiteral("Discord"), QStringLiteral("discord")));
        QVERIFY(!appIncludedInProfile(rec, QStringLiteral("Browser"), QStringLiteral("browser")));
        // Exclude-selected keeps every app that is not explicitly excluded.
        QVERIFY(!appIncludedInProfile(stream, QStringLiteral("Discord"), QStringLiteral("discord")));
        QVERIFY(appIncludedInProfile(stream, QStringLiteral("Roblox"), QStringLiteral("roblox")));
        QVERIFY(appIncludedInProfile(stream, QStringLiteral("Browser"), QStringLiteral("browser")));

        stream.appMode = AppRoutingMode::CaptureAll;
        QVERIFY(appIncludedInProfile(stream, QStringLiteral("Discord"), QStringLiteral("discord")));
        QVERIFY(!appIncludedInProfile(rec, QStringLiteral("Browser"), QStringLiteral("browser")));
    }

    void exclusionDoesNotLeakBetweenProfiles()
    {
        AudioProfile rec;
        rec.appMode = AppRoutingMode::ExcludeSelected;
        AudioProfile stream;
        stream.appMode = AppRoutingMode::ExcludeSelected;
        setAppSelection(rec, QStringLiteral("Discord"), QStringLiteral("discord.1"), QStringLiteral("Discord"), false, 1.0);
        setAppSelection(stream, QStringLiteral("Discord"), QStringLiteral("discord.1"), QStringLiteral("Discord"), true, 1.0);
        QVERIFY(!appIncludedInProfile(rec, QStringLiteral("Discord"), QStringLiteral("discord.1")));
        QVERIFY(appIncludedInProfile(stream, QStringLiteral("Discord"), QStringLiteral("discord.1")));
    }

    void muteAndVolumeAreIndependent()
    {
        AudioProfile rec;
        AudioProfile stream;
        rec.appMode = AppRoutingMode::CaptureAll;
        stream.appMode = AppRoutingMode::CaptureAll;
        setAppVolume(rec, QStringLiteral("Discord"), QStringLiteral("discord.1"), 0.25);
        setAppVolume(stream, QStringLiteral("Discord"), QStringLiteral("discord.1"), 0.9);
        setAppMuted(rec, QStringLiteral("Discord"), QStringLiteral("discord.1"), true);
        double recVol = 0.0;
        double streamVol = 0.0;
        bool recMuted = false;
        bool streamMuted = false;
        QVERIFY(appIncludedInProfile(rec, QStringLiteral("Discord"), QStringLiteral("discord.1"), &recVol, &recMuted));
        QVERIFY(appIncludedInProfile(stream, QStringLiteral("Discord"), QStringLiteral("discord.1"), &streamVol, &streamMuted));
        QCOMPARE(recVol, 0.25);
        QCOMPARE(streamVol, 0.9);
        QVERIFY(recMuted);
        QVERIFY(!streamMuted);
        setAppMuted(rec, QStringLiteral("Discord"), QStringLiteral("discord.1"), false);
        QVERIFY(appIncludedInProfile(rec, QStringLiteral("Discord"), QStringLiteral("discord.1"), &recVol, &recMuted));
        QVERIFY(!recMuted);
        QCOMPARE(recVol, 0.25);
    }

    void stableAppIdMatchesRestartedApp()
    {
        AudioProfile profile;
        profile.appMode = AppRoutingMode::ExcludeSelected;
        setAppSelection(profile, QStringLiteral("Old Binary Name"), QStringLiteral("old-123"),
                        QStringLiteral("Discord"), false, 0.4, QStringLiteral("com.discordapp.Discord"));
        setAppMuted(profile, QStringLiteral("Discord"), QStringLiteral("new-456"), true,
                    QStringLiteral("com.discordapp.Discord"));
        // A restart changes the node and may change the advertised name, but
        // the stable application id restores exclusion, volume and mute.
        double volume = 0.0;
        bool muted = false;
        const AppSelection *found = findAppSelection(profile, QStringLiteral("Discord"),
                                                     QStringLiteral("new-456"),
                                                     QStringLiteral("com.discordapp.Discord"));
        QVERIFY(found != nullptr);
        QCOMPARE(found->volume, 0.4);
        QVERIFY(found->muted);
        QVERIFY(!appIncludedInProfile(profile, QStringLiteral("Discord"), QStringLiteral("new-456"),
                                      &volume, &muted, QStringLiteral("com.discordapp.Discord")));
    }

    void audioSettingsRoundTripAllPhase3Fields()
    {
        AppSettings s = AppSettings::defaults();
        s.recordingAudio.appMode = AppRoutingMode::IncludeSelected;
        s.recordingAudio.appsFollowDefault = false;
        s.recordingAudio.micMonitor = true;
        s.recordingAudio.micMonitorVolume = 0.35;
        s.recordingAudio.micGainDb = 7.5;
        s.recordingAudio.micNoiseSuppression = true;
        s.recordingAudio.micNoiseGateEnabled = true;
        s.recordingAudio.micNoiseGateThresholdDb = -38.0;
        s.recordingAudio.micCompressorEnabled = true;
        s.recordingAudio.micCompressorThresholdDb = -22.0;
        s.recordingAudio.micCompressorRatio = 4.5;
        s.recordingAudio.micChannel = QStringLiteral("left");
        s.recordingAudio.micMuted = true;
        s.recordingAudio.desktopMuted = true;
        s.recordingAudio.appsMuted = true;
        s.recordingAudio.audioCodec = QStringLiteral("opus");
        s.recordingAudio.audioSampleRate = 48000;
        s.recordingAudio.audioChannels = 1;
        s.recordingAudio.audioBitrateKbps = 96;
        s.recordingAudio.trackCount = 3;
        s.recordingAudio.tracks[0].name = QStringLiteral("Game");
        s.recordingAudio.tracks[0].volume = 0.8;
        s.recordingAudio.tracks[0].muted = true;
        s.recordingAudio.tracks[1].apps = false;
        s.recordingAudio.tracks[1].appNames = QStringList{QStringLiteral("Discord")};
        s.recordingAudio.tracks[2].enabled = false;
        s.recordingAudio.apps.clear();
        setAppSelection(s.recordingAudio, QStringLiteral("Discord"), QStringLiteral("discord.2"),
                        QStringLiteral("Discord"), false, 0.6, QStringLiteral("discord"));
        s.recordingAudio.apps[0].muted = true;
        s.streamingAudio.appMode = AppRoutingMode::ExcludeSelected;
        s.streamingAudio.audioCodec = QStringLiteral("aac");
        s.streamingAudio.audioSampleRate = 44100;
        s.streamingAudio.audioBitrateKbps = 128;

        const AppSettings back = AppSettings::fromJson(s.toJson());
        QCOMPARE(back.recordingAudio.appMode, AppRoutingMode::IncludeSelected);
        QVERIFY(back.recordingAudio.micMonitor);
        QCOMPARE(back.recordingAudio.micMonitorVolume, 0.35);
        QCOMPARE(back.recordingAudio.micGainDb, 7.5);
        QVERIFY(back.recordingAudio.micNoiseSuppression);
        QVERIFY(back.recordingAudio.micNoiseGateEnabled);
        QCOMPARE(back.recordingAudio.micNoiseGateThresholdDb, -38.0);
        QVERIFY(back.recordingAudio.micCompressorEnabled);
        QCOMPARE(back.recordingAudio.micCompressorRatio, 4.5);
        QCOMPARE(back.recordingAudio.micChannel, QStringLiteral("left"));
        QVERIFY(back.recordingAudio.micMuted);
        QVERIFY(back.recordingAudio.desktopMuted);
        QVERIFY(back.recordingAudio.appsMuted);
        QCOMPARE(back.recordingAudio.audioCodec, QStringLiteral("opus"));
        QCOMPARE(back.recordingAudio.audioChannels, 1);
        QCOMPARE(back.recordingAudio.audioBitrateKbps, 96);
        QCOMPARE(back.recordingAudio.trackCount, 3);
        QCOMPARE(back.recordingAudio.tracks[0].name, QStringLiteral("Game"));
        QCOMPARE(back.recordingAudio.tracks[0].volume, 0.8);
        QVERIFY(back.recordingAudio.tracks[0].muted);
        QVERIFY(!back.recordingAudio.tracks[1].apps);
        QCOMPARE(back.recordingAudio.tracks[1].appNames, QStringList{QStringLiteral("Discord")});
        QVERIFY(!back.recordingAudio.tracks[2].enabled);
        QCOMPARE(back.recordingAudio.apps.size(), 1);
        QCOMPARE(back.recordingAudio.apps[0].volume, 0.6);
        QVERIFY(back.recordingAudio.apps[0].muted);
        QCOMPARE(back.streamingAudio.appMode, AppRoutingMode::ExcludeSelected);
        QCOMPARE(back.streamingAudio.audioSampleRate, 44100);
        QCOMPARE(back.recordingAudio, s.recordingAudio);
        QCOMPARE(back.streamingAudio, s.streamingAudio);
    }

    void legacyFollowDefaultMigratesToMode()
    {
        QJsonObject json = AppSettings::defaults().toJson();
        QJsonObject audio = json.value(QStringLiteral("recording_audio")).toObject();
        audio.remove(QStringLiteral("app_mode"));
        audio.insert(QStringLiteral("apps_follow_default"), false);
        json.insert(QStringLiteral("recording_audio"), audio);
        const AppSettings s = AppSettings::fromJson(json);
        QCOMPARE(s.recordingAudio.appMode, AppRoutingMode::IncludeSelected);
        QVERIFY(!appIncludedInProfile(s.recordingAudio, QStringLiteral("Game"), QStringLiteral("game.1")));
    }

    void qualityValidation()
    {
        AudioProfile p;
        QString error;
        QVERIFY(validateAudioQuality(p, true, &error));
        QCOMPARE(p.audioCodec, QStringLiteral("aac"));
        QCOMPARE(p.audioSampleRate, 48000);
        QCOMPARE(p.audioChannels, 2);

        p.audioCodec = QStringLiteral("opus");
        p.audioSampleRate = 44100;
        QVERIFY(!validateAudioQuality(p, true, &error));
        QVERIFY(error.contains(QStringLiteral("Opus")));
        p.audioSampleRate = 48000;
        p.audioChannels = 1;
        p.audioBitrateKbps = 64;
        QVERIFY(validateAudioQuality(p, true, &error));

        p.audioChannels = 6;
        QVERIFY(!validateAudioQuality(p, true, &error));
        p.audioChannels = 2;
        p.audioBitrateKbps = 8;
        QVERIFY(!validateAudioQuality(p, true, &error));
        p.audioCodec = QStringLiteral("mp3");
        p.audioBitrateKbps = 128;
        QVERIFY(!validateAudioQuality(p, false, &error));
    }

    void sanitizeClampsAudioProcessingAndQuality()
    {
        AppSettings s = AppSettings::defaults();
        s.recordingAudio.micVolume = 9.0;
        s.recordingAudio.micGainDb = 99.0;
        s.recordingAudio.micChannel = QStringLiteral("surround");
        s.recordingAudio.appMode = AppRoutingMode::CaptureAll;
        s.recordingAudio.appsFollowDefault = false;
        s.recordingAudio.audioCodec = QStringLiteral("opus");
        s.recordingAudio.audioSampleRate = 44100;
        s.recordingAudio.audioBitrateKbps = 4;
        s.recordingAudio.tracks[0].name = QString(80, QLatin1Char('x'));
        s.sanitize();
        QCOMPARE(s.recordingAudio.micVolume, 2.0);
        QCOMPARE(s.recordingAudio.micGainDb, 24.0);
        QCOMPARE(s.recordingAudio.micChannel, QStringLiteral("stereo"));
        QCOMPARE(s.recordingAudio.appMode, AppRoutingMode::CaptureAll);
        QVERIFY(s.recordingAudio.appsFollowDefault);
        QCOMPARE(s.recordingAudio.audioSampleRate, 48000);
        QCOMPARE(s.recordingAudio.audioBitrateKbps, 16);
        QCOMPARE(s.recordingAudio.tracks[0].name.size(), 48);
    }

    void micProcessorChannelSelectionAndGain()
    {
        AudioProfile p;
        p.micEnabled = true;
        std::vector<float> stereo(64 * 2);
        for (int i = 0; i < 64; ++i) {
            stereo[size_t(i) * 2] = 0.25f;
            stereo[size_t(i) * 2 + 1] = -0.5f;
        }
        MicProcessor left;
        p.micChannel = QStringLiteral("left");
        left.process(stereo.data(), 64, p);
        QCOMPARE(stereo[0], 0.25f);
        QCOMPARE(stereo[1], 0.25f);

        for (int i = 0; i < 64; ++i) {
            stereo[size_t(i) * 2] = 0.25f;
            stereo[size_t(i) * 2 + 1] = -0.5f;
        }
        MicProcessor right;
        p.micChannel = QStringLiteral("right");
        right.process(stereo.data(), 64, p);
        QCOMPARE(stereo[0], -0.5f);
        QCOMPARE(stereo[1], -0.5f);

        for (int i = 0; i < 64; ++i) {
            stereo[size_t(i) * 2] = 0.25f;
            stereo[size_t(i) * 2 + 1] = -0.5f;
        }
        MicProcessor mono;
        p.micChannel = QStringLiteral("mono");
        mono.process(stereo.data(), 64, p);
        QCOMPARE(stereo[0], -0.125f);
        QCOMPARE(stereo[1], -0.125f);

        for (int i = 0; i < 64; ++i) {
            stereo[size_t(i) * 2] = 0.2f;
            stereo[size_t(i) * 2 + 1] = 0.2f;
        }
        MicProcessor gain;
        p.micChannel = QStringLiteral("stereo");
        p.micGainDb = 6.0;
        gain.process(stereo.data(), 64, p);
        QVERIFY(stereo[0] > 0.38f && stereo[0] < 0.42f);
    }

    void micProcessorGateCompressorAndNoiseSuppression()
    {
        AudioProfile p;
        p.micNoiseGateEnabled = true;
        p.micNoiseGateThresholdDb = -20.0;
        p.micChannel = QStringLiteral("stereo");
        std::vector<float> quiet(480 * 2, 0.005f);
        MicProcessor gate;
        for (int block = 0; block < 80; ++block)
            gate.process(quiet.data(), 480, p);
        QVERIFY(std::fabs(quiet[0]) < 0.001f);

        p.micNoiseGateEnabled = false;
        p.micCompressorEnabled = true;
        p.micCompressorThresholdDb = -18.0;
        p.micCompressorRatio = 8.0;
        const std::vector<float> loudInput(480 * 2, 0.8f);
        std::vector<float> loud = loudInput;
        MicProcessor comp;
        for (int block = 0; block < 120; ++block) {
            loud = loudInput;
            comp.process(loud.data(), 480, p);
        }
        QVERIFY(loud[0] < 0.55f);
        QVERIFY(loud[0] > 0.1f);

        p.micCompressorEnabled = false;
        p.micNoiseSuppression = true;
        const std::vector<float> noiseInput(480 * 2, 0.004f);
        std::vector<float> noise = noiseInput;
        MicProcessor suppress;
        for (int block = 0; block < 260; ++block) {
            noise = noiseInput;
            suppress.process(noise.data(), 480, p);
        }
        QVERIFY(std::fabs(noise[0]) < 0.004f);
    }

    void trackObjectNamesVolumesAppsAndQuality()
    {
        AudioProfile profile;
        AudioProfileObject object(&profile, true, [] {});
        object.setTrackName(0, QStringLiteral("  Game audio  "));
        object.setTrackVolume(0, 0.5);
        object.setTrack(0, QStringLiteral("muted"), true);
        object.setTrackApp(1, QStringLiteral("Discord"), true);
        object.setTrackApp(1, QStringLiteral("discord"), true);
        QCOMPARE(profile.tracks[0].name, QStringLiteral("Game audio"));
        QCOMPARE(profile.tracks[0].volume, 0.5);
        QVERIFY(profile.tracks[0].muted);
        QCOMPARE(profile.tracks[1].appNames, QStringList{QStringLiteral("Discord")});
        object.setTrackApp(1, QStringLiteral("Discord"), false);
        QVERIFY(profile.tracks[1].appNames.isEmpty());

        object.setAudioCodec(QStringLiteral("opus"));
        QCOMPARE(object.audioCodec(), QStringLiteral("opus"));
        object.setAudioSampleRate(44100);
        QCOMPARE(object.audioSampleRate(), 48000);
        object.setAudioCodec(QStringLiteral("aac"));
        object.setAudioSampleRate(44100);
        object.setAudioChannels(1);
        object.setAudioBitrateKbps(128);
        QCOMPARE(object.audioSampleRate(), 44100);
        QCOMPARE(object.audioChannels(), 1);
        QCOMPARE(object.audioBitrateKbps(), 128);
        object.setAppModeIndex(2);
        QCOMPARE(object.appMode(), QStringLiteral("capture_all"));
    }

    void audioEncoderSupportsCodecsRatesAndMono()
    {
        auto encode = [](const QString &codec, int rate, int channels, int kbps) {
            AudioEncoder enc;
            QString error;
            if (!enc.open(codec, rate, channels, kbps, &error))
                return -1;
            std::vector<float> block(960 * 2);
            for (int i = 0; i < 960; ++i) {
                const float s = 0.25f * std::sin(2.0f * 3.14159265f * 440.0f * float(i) / 48000.0f);
                block[size_t(i) * 2] = s;
                block[size_t(i) * 2 + 1] = s;
            }
            int packets = 0;
            for (int i = 0; i < 50; ++i) {
                std::vector<AVPacket *> emitted;
                enc.feed(block.data(), 960, emitted);
                packets += int(emitted.size());
                for (AVPacket *p : emitted) av_packet_free(&p);
            }
            std::vector<AVPacket *> tail;
            enc.flush(tail);
            packets += int(tail.size());
            for (AVPacket *p : tail) av_packet_free(&p);
            return packets;
        };
        QVERIFY(encode(QStringLiteral("aac"), 48000, 2, 192) > 5);
        QVERIFY(encode(QStringLiteral("aac"), 44100, 1, 96) > 5);
        QVERIFY(encode(QStringLiteral("opus"), 48000, 2, 128) > 5);
        QVERIFY(encode(QStringLiteral("opus"), 48000, 1, 64) > 5);
        QCOMPARE(encode(QStringLiteral("opus"), 44100, 2, 128), -1);
        QCOMPARE(encode(QStringLiteral("mp3"), 48000, 2, 128), -1);
        AudioEncoder bad;
        QString error;
        QVERIFY(!bad.open(QStringLiteral("opus"), 44100, 2, 128, &error));
        QVERIFY(error.contains(QStringLiteral("48 kHz")));
    }
};

QTEST_GUILESS_MAIN(TestAudio)
#include "tst_audio.moc"
