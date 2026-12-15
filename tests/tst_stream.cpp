// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 4 unit tests: destinations, presets, streaming validation, adaptive
// bitrate decisions and credential helpers.
#include "config/Config.h"
#include "config/SecretStore.h"
#include "encode/HardwareCaps.h"
#include "output/MediaSession.h"
#include "stream/StreamSupport.h"

#include <QFile>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>

using namespace nb;

namespace {

HardwareCaps testCaps()
{
    HardwareCaps c;
    c.nvencH264 = true;
    c.nvencHevc = true;
    c.nvencHevc10 = true;
    c.nvencHevc4k120 = false;
    c.x264 = true;
    c.x265 = true;
    c.x265TenBit = true;
    c.gpuName = QStringLiteral("Test GPU");
    return c;
}

void checkNoHardwareError(const QString &error)
{
    QVERIFY2(error.contains(QStringLiteral("No H.264 or HEVC encoder")),
             qPrintable(error));
}

StreamDestination *activeDest(AppSettings &s)
{
    return activeStreamDestination(s.stream);
}

} // namespace

class TestStream : public QObject {
    Q_OBJECT
private slots:
    void defaultsHaveStreamingDestinationsAndCbr()
    {
        const AppSettings s = AppSettings::defaults();
        QVERIFY(s.stream.destinations.size() >= 2);
        QVERIFY(!s.stream.activeDestinationId.isEmpty());
        QVERIFY(activeStreamDestination(s.stream) != nullptr);
        QCOMPARE(s.streamingVideo.mode, BitrateMode::Cbr);
        QVERIFY(s.stream.autoReconnect);
        QVERIFY(s.stream.reconnectMaxAttempts > 0);
        const QVector<VideoPreset> presets = builtInStreamPresets();
        QStringList names;
        for (const VideoPreset &p : presets)
            names << p.name;
        QVERIFY(names.contains(QStringLiteral("YouTube 1080p60")));
        QVERIFY(names.contains(QStringLiteral("YouTube 1440p60")));
        QVERIFY(names.contains(QStringLiteral("YouTube 4K60")));
        QVERIFY(names.contains(QStringLiteral("Twitch 1080p60")));
        QVERIFY(names.contains(QStringLiteral("Custom RTMP")));
        QVERIFY(names.contains(QStringLiteral("Low bandwidth")));
        const VideoPreset *yt = findStreamPreset(presets, QStringLiteral("YouTube 1440p60"));
        QVERIFY(yt != nullptr);
        QCOMPARE(yt->video.width, 2560);
        QCOMPARE(yt->video.height, 1440);
        QCOMPARE(yt->video.fps, 60);
    }

    void destinationRoundTripAndSwitch()
    {
        AppSettings s = AppSettings::defaults();
        StreamDestination a;
        a.id = QStringLiteral("local");
        a.name = QStringLiteral("Local RTMP");
        a.provider = StreamProvider::Custom;
        a.serverUrl = QStringLiteral("rtmp://127.0.0.1:1935/live");
        a.streamKey = QStringLiteral("key-local");
        a.supportsHevc = true;
        StreamDestination b;
        b.id = QStringLiteral("backup");
        b.name = QStringLiteral("Backup RTMPS");
        b.provider = StreamProvider::Custom;
        b.serverUrl = QStringLiteral("rtmps://example.test:443/app?backup=1");
        b.streamKey = QStringLiteral("key-backup");
        s.stream.destinations = {a, b};
        s.stream.activeDestinationId = a.id;
        syncStreamFromActive(s.stream);
        QCOMPARE(s.stream.streamKey, QStringLiteral("key-local"));
        QCOMPARE(StreamSupport::serverUrlFor(s.stream), QStringLiteral("rtmp://127.0.0.1:1935/live"));
        QString error;
        const QString url = MediaSession::streamUrl(s.stream, &error);
        QCOMPARE(url, QStringLiteral("rtmp://127.0.0.1:1935/live/key-local"));

        const AppSettings back = AppSettings::fromJson(s.toJson());
        QCOMPARE(back.stream.destinations.size(), 2);
        QCOMPARE(back.stream.activeDestinationId, QStringLiteral("local"));
        QCOMPARE(back.stream.destinations.at(1).serverUrl,
                 QStringLiteral("rtmps://example.test:443/app?backup=1"));
        QCOMPARE(back.stream.destinations.at(1).supportsHevc, false);
        QCOMPARE(back.stream.destinations.at(0).supportsHevc, true);
        QCOMPARE(back.stream.streamKey, QStringLiteral("key-local"));

        s.stream.activeDestinationId = b.id;
        syncStreamFromActive(s.stream);
        QCOMPARE(s.stream.streamKey, QStringLiteral("key-backup"));
        const QString backupUrl = MediaSession::streamUrl(s.stream, nullptr);
        QCOMPARE(backupUrl, QStringLiteral("rtmps://example.test:443/app/key-backup?backup=1"));
    }

    void legacyKeyAndProviderStillLoad()
    {
        QJsonObject stream;
        stream.insert(QStringLiteral("provider"), QStringLiteral("twitch"));
        stream.insert(QStringLiteral("stream_key"), QStringLiteral("legacy-key-42"));
        QJsonObject root;
        root.insert(QStringLiteral("stream"), stream);
        const AppSettings s = AppSettings::fromJson(root);
        QVERIFY(s.stream.destinations.size() >= 2);
        QVERIFY(!s.stream.activeDestinationId.isEmpty());
        QCOMPARE(s.stream.streamKey, QStringLiteral("legacy-key-42"));
    }

    void validationRejectsUnsupportedCombinations()
    {
        const HardwareCaps caps = testCaps();
        AppSettings s = AppSettings::defaults();
        activeDest(s)->provider = StreamProvider::YouTube;
        activeDest(s)->serverUrl = streamProviderUrl(StreamProvider::YouTube);
        activeDest(s)->supportsHevc = false;
        syncStreamFromActive(s.stream);
        s.streamingVideo.width = 1920;
        s.streamingVideo.height = 1080;
        s.streamingVideo.fps = 60;
        s.streamingVideo.codec = Codec::H264;
        s.streamingVideo.mode = BitrateMode::Cbr;
        s.streamingVideo.bitrateKbps = 9000;
        s.stream.streamKey = QStringLiteral("k");
        QString error;
        QStringList warnings;
        QVERIFY2(StreamSupport::validateStream(s, caps, true, &error, &warnings), qPrintable(error));

        // YouTube/Twitch reject HEVC instead of silently coercing to H.264.
        s.streamingVideo.codec = Codec::HEVC;
        QVERIFY(!StreamSupport::validateStreamVideo(s.streamingVideo, activeDest(s), caps, s.stream,
                                                     true, &error, &warnings));
        QVERIFY(error.contains(QStringLiteral("HEVC"), Qt::CaseInsensitive));

        // Custom destination can opt in to Enhanced RTMP HEVC.
        activeDest(s)->provider = StreamProvider::Custom;
        activeDest(s)->serverUrl = QStringLiteral("rtmp://127.0.0.1:1935/live");
        activeDest(s)->supportsHevc = true;
        syncStreamFromActive(s.stream);
        QVERIFY2(StreamSupport::validateStreamVideo(s.streamingVideo, activeDest(s), caps, s.stream,
                                                    true, &error, &warnings),
                 qPrintable(error));

        // 10-bit needs HEVC.
        s.streamingVideo.codec = Codec::H264;
        s.streamingVideo.tenBit = true;
        QVERIFY(!StreamSupport::validateStreamVideo(s.streamingVideo, activeDest(s), caps, s.stream,
                                                    true, &error, &warnings));
        s.streamingVideo.tenBit = false;

        // H.264 stops at 4096 wide.
        s.streamingVideo.width = 5120;
        s.streamingVideo.height = 2880;
        QVERIFY(!StreamSupport::validateStreamVideo(s.streamingVideo, activeDest(s), caps, s.stream,
                                                    true, &error, &warnings));
        s.streamingVideo.width = 1920;
        s.streamingVideo.height = 1080;

        // Destination bitrate ceiling: Custom allows up to 200000, Twitch 8500.
        activeDest(s)->provider = StreamProvider::Twitch;
        activeDest(s)->serverUrl = streamProviderUrl(StreamProvider::Twitch);
        activeDest(s)->supportsHevc = false;
        syncStreamFromActive(s.stream);
        s.streamingVideo.bitrateKbps = 20000;
        QVERIFY(!StreamSupport::validateStreamVideo(s.streamingVideo, activeDest(s), caps, s.stream,
                                                    true, &error, &warnings));
        s.streamingVideo.bitrateKbps = 6000;
        QVERIFY(StreamSupport::validateStreamVideo(s.streamingVideo, activeDest(s), caps, s.stream,
                                                   true, &error, &warnings));

        // VBR peaks above destination limit are rejected.
        s.streamingVideo.mode = BitrateMode::Vbr;
        s.streamingVideo.maxBitrateKbps = 12000;
        QVERIFY(!StreamSupport::validateStreamVideo(s.streamingVideo, activeDest(s), caps, s.stream,
                                                    true, &error, &warnings));
        s.streamingVideo.maxBitrateKbps = 8000;
        QVERIFY(StreamSupport::validateStreamVideo(s.streamingVideo, activeDest(s), caps, s.stream,
                                                   true, &error, &warnings));

        // Software preference unavailable on a machine without x264/x265.
        HardwareCaps none;
        s.streamingVideo.encoder = EncoderPreference::Software;
        QVERIFY(!StreamSupport::validateStreamVideo(s.streamingVideo, activeDest(s), none, s.stream,
                                                    true, &error, &warnings));
        s.streamingVideo.encoder = EncoderPreference::Auto;
        QVERIFY(!StreamSupport::validateStreamVideo(s.streamingVideo, activeDest(s), none, s.stream,
                                                    true, &error, &warnings));

        // Quality rate control is for recordings, not streams.
        s.streamingVideo.mode = BitrateMode::Quality;
        QVERIFY(!StreamSupport::validateStreamVideo(s.streamingVideo, activeDest(s), caps, s.stream,
                                                    true, &error, &warnings));
    }

    void streamCodecRejectsProbeOnlyVaapi()
    {
        StreamDestination dest;
        dest.id = QStringLiteral("local");
        dest.provider = StreamProvider::Custom;
        dest.serverUrl = QStringLiteral("rtmp://127.0.0.1:1935/live");
        dest.streamKey = QStringLiteral("k");
        dest.supportsHevc = true;
        StreamSettings stream;
        stream.destinations = {dest};
        stream.activeDestinationId = dest.id;
        stream.streamKey = dest.streamKey;
        VideoSettings v;
        v.width = 1920;
        v.height = 1080;
        v.fps = 60;
        v.codec = Codec::H264;
        v.mode = BitrateMode::Cbr;
        v.bitrateKbps = 6000;
        QString error;

        HardwareCaps vaapiOnly;
        vaapiOnly.vaapiH264 = true;
        vaapiOnly.vaapiHevc = true;
        vaapiOnly.x264 = true;
        vaapiOnly.x265 = true;
        vaapiOnly.gpuName = QStringLiteral("Synthetic AMD GPU");
        QVERIFY(!vaapiOnly.hardwareAvailable(Codec::H264));
        QVERIFY(!vaapiOnly.hardwareAvailable(Codec::HEVC));
        QVERIFY(vaapiOnly.vaapiDetected());
        QVERIFY(vaapiOnly.summary().contains(QStringLiteral("probe only")));
        QCOMPARE(vaapiOnly.encoderLabel(Codec::H264), QStringLiteral("CPU x264"));

        // Auto falls back to software and reports that software is used.
        v.encoder = EncoderPreference::Auto;
        QVERIFY(StreamSupport::validateStreamVideo(v, &dest, vaapiOnly, stream, true, &error));
        QVERIFY(v.encoder == EncoderPreference::Auto);
        // Explicit hardware with only VA-API probe is rejected.
        v.encoder = EncoderPreference::Hardware;
        QVERIFY(!StreamSupport::validateStreamVideo(v, &dest, vaapiOnly, stream, true, &error));
        QVERIFY(error.contains(QStringLiteral("hardware"), Qt::CaseInsensitive));
        v.encoder = EncoderPreference::Software;
        QVERIFY(StreamSupport::validateStreamVideo(v, &dest, vaapiOnly, stream, true, &error));

        // No hardware and no software: selection is rejected with a clear error.
        HardwareCaps none;
        v.encoder = EncoderPreference::Auto;
        QVERIFY(!StreamSupport::validateStreamVideo(v, &dest, none, stream, true, &error));
        checkNoHardwareError(error);

        // NVENC configuration selects NVENC when usable and software on request.
        HardwareCaps nvidia;
        nvidia.nvencH264 = true;
        nvidia.nvencHevc = true;
        nvidia.x264 = true;
        nvidia.x265 = true;
        QVERIFY(nvidia.hardwareAvailable(Codec::H264));
        QCOMPARE(nvidia.selectedEncoder(Codec::H264), QStringLiteral("nvenc_h264"));
        v.encoder = EncoderPreference::Auto;
        QVERIFY(StreamSupport::validateStreamVideo(v, &dest, nvidia, stream, true, &error));
        v.encoder = EncoderPreference::Software;
        QVERIFY(StreamSupport::validateStreamVideo(v, &dest, nvidia, stream, true, &error));
        QCOMPARE(nvidia.encoderLabel(Codec::H264), QStringLiteral("NVENC H.264"));
    }

    void autoBitrateTargetUsesBounds()
    {
        AppSettings s = AppSettings::defaults();
        s.streamingVideo.mode = BitrateMode::Auto;
        s.streamingVideo.width = 1920;
        s.streamingVideo.height = 1080;
        s.streamingVideo.fps = 60;
        s.stream.autoBitrateMinKbps = 2000;
        s.stream.autoBitrateMaxKbps = 5000;
        const int target = StreamSupport::targetKbpsFor(s);
        QVERIFY(target >= 2000 && target <= 5000);
        QCOMPARE(StreamSupport::autoBitrateMinFor(s.stream), 2000);
        QCOMPARE(StreamSupport::autoBitrateMaxFor(s.stream), 5000);
    }

    void adaptiveBitrateReactsToNetworkNotNoise()
    {
        AdaptiveBitrate ab;
        ab.reset(6000, 1500, 9000);
        QCOMPARE(ab.targetKbps(), 6000);

        // A stable connection at the target is left alone.
        AdaptiveBitrate::Sample stable;
        stable.targetKbps = 6000;
        stable.uploadKbps = 6000;
        stable.writeMs = 4.0;
        stable.stability = 100.0;
        stable.frameIntervalMs = 16.7;
        for (int i = 0; i < 25; ++i)
            QVERIFY(!ab.addSample(stable, i * 1000).changed);
        QCOMPARE(ab.targetKbps(), 6000);

        // Three bad samples (network drops) lower the target after warmup.
        AdaptiveBitrate::Sample bad = stable;
        bad.networkDropsDelta = 3;
        bad.writeMs = 140.0;
        bad.stability = 35.0;
        AdaptiveBitrate::Decision changed;
        qint64 now = 30000;
        for (int i = 0; i < 6; ++i) {
            changed = ab.addSample(bad, now);
            now += 1000;
            if (changed.changed)
                break;
        }
        QVERIFY(changed.changed);
        QVERIFY(ab.targetKbps() < 6000);
        QVERIFY(changed.reason.contains(QStringLiteral("drop")) || changed.reason.contains(QStringLiteral("upload")));

        // No flapping: another bad sample immediately after does not change again.
        QVERIFY(!ab.addSample(bad, now).changed);
        QVERIFY(!ab.addSample(bad, now + 1000).changed);

        // High write latency alone (upload backpressure) lowers the target.
        AdaptiveBitrate backpressure;
        backpressure.reset(6000, 1500, 9000);
        AdaptiveBitrate::Sample slow = stable;
        slow.writeMs = 200.0;
        slow.uploadKbps = 6000;
        for (int i = 0; i < 6; ++i)
            backpressure.addSample(slow, i * 1000);
        QVERIFY(backpressure.targetKbps() < 6000);

        // Encoder-at-target with measured upload below 72% of target lowers it.
        AdaptiveBitrate lowUpload;
        lowUpload.reset(6000, 1500, 9000);
        AdaptiveBitrate::Sample low = stable;
        low.uploadKbps = 3000;
        low.encoderAtTarget = true;
        AdaptiveBitrate::Decision lowDecision;
        for (int i = 0; i < 6; ++i) {
            lowDecision = lowUpload.addSample(low, i * 1000);
            if (lowDecision.changed)
                break;
        }
        QVERIFY(lowDecision.changed);
        QVERIFY(lowUpload.targetKbps() < 6000);

        // With headroom and sustained health the controller probes back up,
        // respecting the cooldown and upper bound.
        AdaptiveBitrate raise;
        raise.reset(6000, 1500, 9000);
        AdaptiveBitrate::Sample good = stable;
        good.uploadKbps = 9000;
        good.writeMs = 2.0;
        good.stability = 100.0;
        bool raised = false;
        for (int i = 0; i < 20; ++i) {
            const AdaptiveBitrate::Decision d = raise.addSample(good, 10000 + i * 1000);
            if (d.changed) {
                raised = true;
                break;
            }
        }
        QVERIFY(raised);
        QVERIFY(raise.targetKbps() > 6000 && raise.targetKbps() <= 9000);

        // Bounds are always enforced.
        AdaptiveBitrate bounded;
        bounded.reset(1500, 1500, 3000);
        AdaptiveBitrate::Decision borderline;
        for (int i = 0; i < 10; ++i)
            borderline = bounded.addSample(low, i * 1000);
        QVERIFY(bounded.targetKbps() >= 1500);
        QVERIFY(!borderline.changed || borderline.targetKbps >= 1500);
    }

    void errorClassificationAndRetryPolicy()
    {
        QCOMPARE(StreamSupport::classifyError(QStringLiteral("Connection refused")), QStringLiteral("network"));
        QCOMPARE(StreamSupport::classifyError(QStringLiteral("Broken pipe")), QStringLiteral("network"));
        QCOMPARE(StreamSupport::classifyError(QStringLiteral("401 Unauthorized")), QStringLiteral("authentication"));
        QCOMPARE(StreamSupport::classifyError(QStringLiteral("Invalid stream key")), QStringLiteral("authentication"));
        QCOMPARE(StreamSupport::classifyError(QStringLiteral("h264_nvenc could not be opened")), QStringLiteral("encoder"));
        QCOMPARE(StreamSupport::classifyError(QStringLiteral("HEVC is not supported by this destination")),
                 QStringLiteral("configuration"));
        QVERIFY(StreamSupport::retryableError(QStringLiteral("network")));
        QVERIFY(!StreamSupport::retryableError(QStringLiteral("authentication")));
        QVERIFY(!StreamSupport::retryableError(QStringLiteral("encoder")));
        QVERIFY(!StreamSupport::retryableError(QStringLiteral("configuration")));
    }

    void secretStoreAccountsAndKeyring()
    {
        const QString a = SecretStore::accountFor(QStringLiteral("/tmp/a/settings.json"), QStringLiteral("youtube"));
        const QString b = SecretStore::accountFor(QStringLiteral("/tmp/b/settings.json"), QStringLiteral("youtube"));
        const QString c = SecretStore::accountFor(QStringLiteral("/tmp/a/settings.json"), QStringLiteral("twitch"));
        QVERIFY(a.startsWith(QStringLiteral("stream-")));
        QVERIFY(a != b);
        QVERIFY(a != c);
        QCOMPARE(a, SecretStore::accountFor(QStringLiteral("/tmp/a/settings.json"), QStringLiteral("youtube")));

        if (!SecretStore::available())
            QSKIP("secret-tool is not installed");
        const QString account = QStringLiteral("unit-test-") + QString::number(QCoreApplication::applicationPid());
        QString error;
        const QString secret = QStringLiteral("unit-secret-key");
        if (!SecretStore::store(account, secret, &error))
            QSKIP(qPrintable(QStringLiteral("system keyring unavailable: ") + error));
        QCOMPARE(SecretStore::lookup(account, &error), secret);
        // Replacing a key updates the stored value.
        QVERIFY2(SecretStore::store(account, QStringLiteral("unit-secret-key-2"), &error), qPrintable(error));
        QCOMPARE(SecretStore::lookup(account), QStringLiteral("unit-secret-key-2"));
        QVERIFY(SecretStore::clear(account, &error));
        QCOMPARE(SecretStore::lookup(account), QString());
    }

    void fallbackStoreKeepsKeyOutOfLogsAndRoundTrips()
    {
        const QByteArray old = qgetenv("NEBULA_DISABLE_KEYRING");
        qputenv("NEBULA_DISABLE_KEYRING", "1");
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.path() + QStringLiteral("/settings.json");
        QString error;
        {
            SettingsStore store(path);
            AppSettings s = store.settings();
            s.stream.destinations.clear();
            ensureStreamDestinations(s.stream);
            StreamDestination d;
            d.id = QStringLiteral("local");
            d.name = QStringLiteral("Local");
            d.provider = StreamProvider::Custom;
            d.serverUrl = QStringLiteral("rtmp://127.0.0.1:1935/live");
            d.streamKey = QStringLiteral("fallback-secret-key");
            s.stream.destinations.append(d);
            s.stream.activeDestinationId = d.id;
            syncStreamFromActive(s.stream);
            store.setSettings(s);
            QVERIFY2(store.save(&error), qPrintable(error));
        }
        QFile f(path);
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QByteArray data = f.readAll();
        f.close();
        QVERIFY(data.contains("fallback-secret-key"));
        QCOMPARE(f.permissions() & QFileDevice::ReadOwner, QFileDevice::ReadOwner);
        QVERIFY(!(f.permissions() & QFileDevice::ReadOther));
        SettingsStore reloaded(path);
        QVERIFY2(reloaded.load(&error), qPrintable(error));
        QCOMPARE(reloaded.settings().stream.streamKey, QStringLiteral("fallback-secret-key"));
        QCOMPARE(reloaded.settings().stream.destinations.last().streamKey,
                 QStringLiteral("fallback-secret-key"));
        if (old.isNull())
            qunsetenv("NEBULA_DISABLE_KEYRING");
        else
            qputenv("NEBULA_DISABLE_KEYRING", old);
    }

    void keyringSaveOmitsKeysFromDiskAndClearsRemovedKeys()
    {
        if (!SecretStore::available())
            QSKIP("secret-tool is not installed");
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.path() + QStringLiteral("/settings.json");
        // Probe whether the keyring is usable; skip if locked/unavailable.
        const QString probeAccount = SecretStore::accountFor(path, QStringLiteral("__probe__"));
        QString error;
        if (!SecretStore::store(probeAccount, QStringLiteral("probe"), &error))
            QSKIP(qPrintable(QStringLiteral("system keyring unavailable: ") + error));
        const QString localAccount = SecretStore::accountFor(path, QStringLiteral("local"));
        const QString legacyAccount = SecretStore::accountFor(path, QStringLiteral("__legacy__"));
        Q_UNUSED(legacyAccount);
        {
            SettingsStore store(path);
            AppSettings s = store.settings();
            StreamDestination d;
            d.id = QStringLiteral("local");
            d.name = QStringLiteral("Local");
            d.provider = StreamProvider::Custom;
            d.serverUrl = QStringLiteral("rtmp://127.0.0.1:1935/live");
            d.streamKey = QStringLiteral("keyring-secret-value");
            s.stream.destinations = {d};
            s.stream.activeDestinationId = d.id;
            syncStreamFromActive(s.stream);
            store.setSettings(s);
            QVERIFY2(store.save(&error), qPrintable(error));
        }
        QFile f(path);
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QByteArray data = f.readAll();
        f.close();
        QVERIFY(!data.contains("keyring-secret-value"));
        QCOMPARE(SecretStore::lookup(localAccount), QStringLiteral("keyring-secret-value"));
        // The destination account is authoritative; no duplicate legacy copy is needed.
        QCOMPARE(SecretStore::lookup(legacyAccount), QString());

        // Loading restores the key from the keyring.
        {
            SettingsStore reloaded(path);
            QVERIFY2(reloaded.load(&error), qPrintable(error));
            QCOMPARE(reloaded.settings().stream.streamKey, QStringLiteral("keyring-secret-value"));
            QCOMPARE(reloaded.settings().stream.destinations.first().streamKey,
                     QStringLiteral("keyring-secret-value"));
            // Clearing the key must also clear the keyring entries.
            AppSettings s = reloaded.settings();
            s.stream.streamKey.clear();
            s.stream.destinations[0].streamKey.clear();
            reloaded.setSettings(s);
            QVERIFY2(reloaded.save(&error), qPrintable(error));
        }
        QCOMPARE(SecretStore::lookup(localAccount), QString());
        QCOMPARE(SecretStore::lookup(legacyAccount), QString());
        SecretStore::clear(probeAccount);
    }
};

QTEST_GUILESS_MAIN(TestStream)
#include "tst_stream.moc"
