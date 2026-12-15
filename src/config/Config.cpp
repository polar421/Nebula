// SPDX-License-Identifier: GPL-3.0-or-later
#include "config/Config.h"

#include "core/Core.h"
#include "config/SecretStore.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QKeySequence>
#include <QRegularExpression>
#include <QStandardPaths>

#include <algorithm>

namespace nb {
namespace {

QJsonObject videoToJson(const VideoSettings &v)
{
    QJsonObject o;
    o["width"] = v.width;
    o["height"] = v.height;
    o["fps"] = v.fps;
    o["codec"] = int(v.codec);
    o["ten_bit"] = v.tenBit;
    o["color_range"] = int(v.range);
    o["cursor"] = v.recordCursor;
    o["mode"] = int(v.mode);
    o["quality"] = int(v.quality);
    o["bitrate_kbps"] = v.bitrateKbps;
    o["min_bitrate_kbps"] = v.minBitrateKbps;
    o["max_bitrate_kbps"] = v.maxBitrateKbps;
    o["encoder"] = int(v.encoder);
    o["keyframe_seconds"] = v.keyframeSeconds;
    o["max_file_size_mb"] = v.maxFileSizeMb;
    o["color_format"] = v.colorFormat;
    o["scaling"] = v.scaling;
    o["encoder_preset"] = v.encoderPreset;
    o["custom_options"] = v.customOptions;
    o["crop_left"] = v.cropLeft;
    o["crop_top"] = v.cropTop;
    o["crop_right"] = v.cropRight;
    o["crop_bottom"] = v.cropBottom;
    o["aspect_ratio"] = v.aspectRatio;
    return o;
}

VideoSettings videoFromJson(const QJsonObject &o, const VideoSettings &fallback = {})
{
    VideoSettings v = fallback;
    v.width = o.value("width").toInt(v.width);
    v.height = o.value("height").toInt(v.height);
    v.fps = o.value("fps").toInt(v.fps);
    v.codec = Codec(std::clamp(o.value("codec").toInt(int(v.codec)), 0, 1));
    v.tenBit = o.value("ten_bit").toBool(v.tenBit);
    v.range = ColorRange(std::clamp(o.value("color_range").toInt(int(v.range)), 0, 1));
    v.recordCursor = o.value("cursor").toBool(v.recordCursor);
    v.mode = BitrateMode(std::clamp(o.value("mode").toInt(int(v.mode)), 0, 4));
    v.quality = QualityPreset(std::clamp(o.value("quality").toInt(int(v.quality)), 0, 3));
    v.bitrateKbps = o.value("bitrate_kbps").toInt(v.bitrateKbps);
    v.minBitrateKbps = o.value("min_bitrate_kbps").toInt(v.minBitrateKbps);
    v.maxBitrateKbps = o.value("max_bitrate_kbps").toInt(v.maxBitrateKbps);
    v.encoder = EncoderPreference(std::clamp(o.value("encoder").toInt(int(v.encoder)), 0, 2));
    v.keyframeSeconds = o.value("keyframe_seconds").toInt(v.keyframeSeconds);
    v.maxFileSizeMb = o.value("max_file_size_mb").toInt(v.maxFileSizeMb);
    v.colorFormat = o.value("color_format").toString(v.colorFormat);
    v.scaling = o.value("scaling").toString(v.scaling);
    v.encoderPreset = o.value("encoder_preset").toString(v.encoderPreset);
    v.customOptions = o.value("custom_options").toString(v.customOptions);
    v.cropLeft = o.value("crop_left").toInt(v.cropLeft);
    v.cropTop = o.value("crop_top").toInt(v.cropTop);
    v.cropRight = o.value("crop_right").toInt(v.cropRight);
    v.cropBottom = o.value("crop_bottom").toInt(v.cropBottom);
    v.aspectRatio = o.value("aspect_ratio").toString(v.aspectRatio);
    return v;
}

QJsonObject presetToJson(const VideoPreset &p)
{
    QJsonObject o;
    o["id"] = p.id;
    o["name"] = p.name;
    o["builtin"] = p.builtin;
    o["note"] = p.note;
    o["video"] = videoToJson(p.video);
    return o;
}

VideoPreset presetFromJson(const QJsonObject &o)
{
    VideoPreset p;
    p.id = o.value("id").toString();
    p.name = o.value("name").toString();
    p.builtin = false;
    p.note = o.value("note").toString();
    p.video = videoFromJson(o.value("video").toObject());
    return p;
}

QJsonObject trackToJson(const TrackSelection &t)
{
    QJsonObject o;
    o["desktop"] = t.desktop;
    o["mic"] = t.mic;
    o["apps"] = t.apps;
    o["name"] = t.name;
    o["enabled"] = t.enabled;
    o["volume"] = t.volume;
    o["muted"] = t.muted;
    o["app_names"] = QJsonArray::fromStringList(t.appNames);
    return o;
}

QJsonObject audioToJson(const AudioProfile &a)
{
    QJsonObject o;
    o["mic_enabled"] = a.micEnabled;
    o["mic_node"] = a.micNode;
    o["mic_label"] = a.micLabel;
    o["mic_volume"] = a.micVolume;
    o["mic_muted"] = a.micMuted;
    o["mic_monitor"] = a.micMonitor;
    o["mic_monitor_volume"] = a.micMonitorVolume;
    o["mic_gain_db"] = a.micGainDb;
    o["mic_noise_suppression"] = a.micNoiseSuppression;
    o["mic_noise_gate_enabled"] = a.micNoiseGateEnabled;
    o["mic_noise_gate_threshold_db"] = a.micNoiseGateThresholdDb;
    o["mic_compressor_enabled"] = a.micCompressorEnabled;
    o["mic_compressor_threshold_db"] = a.micCompressorThresholdDb;
    o["mic_compressor_ratio"] = a.micCompressorRatio;
    o["mic_channel"] = a.micChannel;
    o["desktop_enabled"] = a.desktopEnabled;
    o["desktop_sink"] = a.desktopSink;
    o["desktop_volume"] = a.desktopVolume;
    o["desktop_muted"] = a.desktopMuted;
    o["apps_follow_default"] = a.appsFollowDefault;
    o["apps_enabled"] = a.appsEnabled;
    o["apps_volume"] = a.appsVolume;
    o["apps_muted"] = a.appsMuted;
    o["app_mode"] = appRoutingModeName(a.appMode);
    o["audio_codec"] = a.audioCodec;
    o["audio_sample_rate"] = a.audioSampleRate;
    o["audio_channels"] = a.audioChannels;
    o["audio_bitrate_kbps"] = a.audioBitrateKbps;
    o["track_count"] = a.trackCount;
    o["extra_mics"] = QJsonArray::fromStringList(a.extraMics);

    QJsonArray apps;
    for (const AppSelection &s : a.apps) {
        QJsonObject app;
        app["app"] = s.appName;
        app["node"] = s.nodeName;
        app["display"] = s.display;
        app["enabled"] = s.enabled;
        app["volume"] = s.volume;
        app["muted"] = s.muted;
        app["app_id"] = s.appId;
        app["icon"] = s.icon;
        app["process_id"] = s.processId;
        apps.append(app);
    }
    o["apps"] = apps;

    QJsonArray tracks;
    for (const TrackSelection &t : a.tracks)
        tracks.append(trackToJson(t));
    o["tracks"] = tracks;
    return o;
}

AudioProfile audioFromJson(const QJsonObject &o, const AudioProfile &fallback = {})
{
    AudioProfile a = fallback;
    a.micEnabled = o.value("mic_enabled").toBool(a.micEnabled);
    a.micNode = o.value("mic_node").toString(a.micNode);
    a.micLabel = o.value("mic_label").toString(a.micLabel);
    a.micVolume = o.value("mic_volume").toDouble(a.micVolume);
    a.micMuted = o.value("mic_muted").toBool(a.micMuted);
    a.micMonitor = o.value("mic_monitor").toBool(a.micMonitor);
    a.micMonitorVolume = o.value("mic_monitor_volume").toDouble(a.micMonitorVolume);
    a.micGainDb = o.value("mic_gain_db").toDouble(a.micGainDb);
    a.micNoiseSuppression = o.value("mic_noise_suppression").toBool(a.micNoiseSuppression);
    a.micNoiseGateEnabled = o.value("mic_noise_gate_enabled").toBool(a.micNoiseGateEnabled);
    a.micNoiseGateThresholdDb = o.value("mic_noise_gate_threshold_db").toDouble(a.micNoiseGateThresholdDb);
    a.micCompressorEnabled = o.value("mic_compressor_enabled").toBool(a.micCompressorEnabled);
    a.micCompressorThresholdDb = o.value("mic_compressor_threshold_db").toDouble(a.micCompressorThresholdDb);
    a.micCompressorRatio = o.value("mic_compressor_ratio").toDouble(a.micCompressorRatio);
    a.micChannel = o.value("mic_channel").toString(a.micChannel);
    a.desktopEnabled = o.value("desktop_enabled").toBool(a.desktopEnabled);
    a.desktopSink = o.value("desktop_sink").toString(a.desktopSink);
    a.desktopVolume = o.value("desktop_volume").toDouble(a.desktopVolume);
    a.desktopMuted = o.value("desktop_muted").toBool(a.desktopMuted);
    const bool legacyFollow = o.value("apps_follow_default").toBool(a.appsFollowDefault);
    a.appsFollowDefault = legacyFollow;
    if (o.contains("app_mode")) {
        AppRoutingMode mode = a.appMode;
        if (appRoutingModeFromName(o.value("app_mode").toString(), &mode))
            a.appMode = mode;
        a.appsFollowDefault = a.appMode != AppRoutingMode::IncludeSelected;
    } else {
        a.appMode = legacyFollow ? AppRoutingMode::ExcludeSelected : AppRoutingMode::IncludeSelected;
    }
    a.appsEnabled = o.value("apps_enabled").toBool(a.appsEnabled);
    a.appsVolume = o.value("apps_volume").toDouble(a.appsVolume);
    a.appsMuted = o.value("apps_muted").toBool(a.appsMuted);
    a.audioCodec = o.value("audio_codec").toString(a.audioCodec);
    a.audioSampleRate = o.value("audio_sample_rate").toInt(a.audioSampleRate);
    a.audioChannels = o.value("audio_channels").toInt(a.audioChannels);
    a.audioBitrateKbps = o.value("audio_bitrate_kbps").toInt(a.audioBitrateKbps);
    a.trackCount = o.value("track_count").toInt(a.trackCount);
    a.extraMics.clear();
    for (const QJsonValue &v : o.value("extra_mics").toArray()) {
        const QString node = v.toString().trimmed();
        if (!node.isEmpty() && !a.extraMics.contains(node))
            a.extraMics.append(node);
    }

    if (o.contains("apps")) {
        a.apps.clear();
        const QJsonArray arr = o.value("apps").toArray();
        for (const QJsonValue &v : arr) {
            const QJsonObject app = v.toObject();
            AppSelection s;
            s.appName = app.value("app").toString();
            s.nodeName = app.value("node").toString();
            s.display = app.value("display").toString(s.appName);
            s.enabled = app.value("enabled").toBool(true);
            s.volume = app.value("volume").toDouble(1.0);
            s.muted = app.value("muted").toBool(false);
            s.appId = app.value("app_id").toString();
            s.icon = app.value("icon").toString();
            s.processId = app.value("process_id").toInt(0);
            if (!s.appName.isEmpty() || !s.nodeName.isEmpty() || !s.appId.isEmpty())
                a.apps.append(s);
        }
    }
    if (o.contains("tracks")) {
        const QJsonArray arr = o.value("tracks").toArray();
        for (int i = 0; i < arr.size() && i < 4; ++i) {
            const QJsonObject t = arr.at(i).toObject();
            a.tracks[i].desktop = t.value("desktop").toBool(a.tracks[i].desktop);
            a.tracks[i].mic = t.value("mic").toBool(a.tracks[i].mic);
            a.tracks[i].apps = t.value("apps").toBool(a.tracks[i].apps);
            a.tracks[i].name = t.value("name").toString(a.tracks[i].name);
            a.tracks[i].enabled = t.value("enabled").toBool(a.tracks[i].enabled);
            a.tracks[i].volume = t.value("volume").toDouble(a.tracks[i].volume);
            a.tracks[i].muted = t.value("muted").toBool(a.tracks[i].muted);
            a.tracks[i].appNames.clear();
            for (const QJsonValue &an : t.value("app_names").toArray())
                a.tracks[i].appNames.append(an.toString());
        }
    }
    return a;
}

QJsonObject sourceToJson(const SourceSettings &s)
{
    QJsonObject o;
    o["kind"] = int(s.kind);
    o["token"] = s.restoreToken;
    o["label"] = s.label;
    o["node"] = s.pipewireNode;
    return o;
}

SourceSettings sourceFromJson(const QJsonObject &o, const SourceSettings &fallback = {})
{
    SourceSettings s = fallback;
    if (o.isEmpty())
        return s;
    s.kind = CaptureKind(std::clamp(o.value("kind").toInt(int(s.kind)), 0, 4));
    s.restoreToken = o.value("token").toString(s.restoreToken);
    s.label = o.value("label").toString(s.label);
    s.pipewireNode = o.value("node").toString(s.pipewireNode);
    return s;
}

QJsonObject profileStreamToJson(const StreamSettings &s)
{
    QJsonObject st;
    st["provider"] = int(s.provider);
    // Never serialise stream URLs into a profile or export: custom RTMP URLs can
    // embed the stream key in the path, query or userinfo. Profiles reference
    // destinations by id/name/provider; live settings keep the URL and key.
    st["preview"] = s.previewEnabled;
    st["auto_reconnect"] = s.autoReconnect;
    st["active_destination_id"] = s.activeDestinationId;
    st["reconnect_max_attempts"] = s.reconnectMaxAttempts;
    st["reconnect_initial_delay_ms"] = s.reconnectInitialDelayMs;
    st["reconnect_max_delay_ms"] = s.reconnectMaxDelayMs;
    st["auto_bitrate_min_kbps"] = s.autoBitrateMinKbps;
    st["auto_bitrate_max_kbps"] = s.autoBitrateMaxKbps;
    QJsonArray dests;
    for (const StreamDestination &d : s.destinations) {
        QJsonObject o;
        o["id"] = d.id;
        o["name"] = d.name;
        o["provider"] = int(d.provider);
        o["supports_hevc"] = d.supportsHevc;
        // Never serialise d.serverUrl or d.streamKey into a profile or export.
        dests.append(o);
    }
    st["destinations"] = dests;
    return st;
}

StreamSettings profileStreamFromJson(const QJsonObject &st, const StreamSettings &fallback = {})
{
    StreamSettings s = fallback;
    if (st.isEmpty())
        return s;
    s.provider = StreamProvider(std::clamp(st.value("provider").toInt(int(s.provider)), 0, 2));
    // Incoming URL fields are ignored even if an older export or an attacker
    // supplies them; URLs stay in live settings and are never imported.
    s.serverUrl.clear();
    s.previewEnabled = st.value("preview").toBool(s.previewEnabled);
    s.autoReconnect = st.value("auto_reconnect").toBool(s.autoReconnect);
    s.activeDestinationId = st.value("active_destination_id").toString();
    s.reconnectMaxAttempts = st.value("reconnect_max_attempts").toInt(s.reconnectMaxAttempts);
    s.reconnectInitialDelayMs = st.value("reconnect_initial_delay_ms").toInt(s.reconnectInitialDelayMs);
    s.reconnectMaxDelayMs = st.value("reconnect_max_delay_ms").toInt(s.reconnectMaxDelayMs);
    s.autoBitrateMinKbps = st.value("auto_bitrate_min_kbps").toInt(s.autoBitrateMinKbps);
    s.autoBitrateMaxKbps = st.value("auto_bitrate_max_kbps").toInt(s.autoBitrateMaxKbps);
    s.streamKey.clear();
    s.destinations.clear();
    for (const QJsonValue &v : st.value("destinations").toArray()) {
        const QJsonObject o = v.toObject();
        StreamDestination d;
        d.id = o.value("id").toString();
        d.name = o.value("name").toString();
        d.provider = StreamProvider(std::clamp(o.value("provider").toInt(0), 0, 2));
        d.serverUrl.clear();
        d.supportsHevc = o.value("supports_hevc").toBool(false);
        if (!d.id.trimmed().isEmpty() || !d.name.trimmed().isEmpty())
            s.destinations.append(d);
    }
    return s;
}

VideoSettings streamDefaults()
{
    VideoSettings v;
    v.width = 1920;
    v.height = 1080;
    v.fps = 60;
    v.codec = Codec::H264;
    v.tenBit = false;
    // CBR is the streaming-compatible default. Auto is an adaptive CBR target.
    v.mode = BitrateMode::Cbr;
    v.quality = QualityPreset::Balanced;
    v.bitrateKbps = 6000;
    v.keyframeSeconds = 2;
    return v;
}

AudioProfile streamingAudioDefaults()
{
    AudioProfile a;
    a.trackCount = 1;
    a.tracks[0] = {true, true, true};
    a.audioBitrateKbps = 160;
    return a;
}

} // namespace

QString codecName(Codec c)
{
    switch (c) {
    case Codec::H264: return QStringLiteral("H.264");
    case Codec::HEVC: return QStringLiteral("HEVC (H.265)");
    }
    return {};
}

QString qualityName(QualityPreset p)
{
    switch (p) {
    case QualityPreset::SmallFiles: return QStringLiteral("Small files");
    case QualityPreset::Balanced: return QStringLiteral("Balanced");
    case QualityPreset::HighQuality: return QStringLiteral("High quality");
    case QualityPreset::Maximum: return QStringLiteral("Maximum quality");
    }
    return {};
}

QString bitrateModeName(BitrateMode m)
{
    switch (m) {
    case BitrateMode::Quality: return QStringLiteral("Automatic quality");
    case BitrateMode::Auto: return QStringLiteral("Automatic bitrate");
    case BitrateMode::Manual: return QStringLiteral("Manual bitrate");
    case BitrateMode::Cbr: return QStringLiteral("Constant bitrate");
    case BitrateMode::Vbr: return QStringLiteral("Variable bitrate");
    }
    return {};
}

QVector<VideoPreset> builtInVideoPresets()
{
    auto make = [](const char *id, const char *name, const char *note, int w, int h, int fps,
                   Codec codec, BitrateMode mode, QualityPreset quality, int kbps,
                   bool tenBit) {
        VideoPreset p;
        p.id = QString::fromLatin1(id);
        p.name = QString::fromLatin1(name);
        p.note = QString::fromLatin1(note);
        p.builtin = true;
        p.video.width = w;
        p.video.height = h;
        p.video.fps = fps;
        p.video.codec = codec;
        p.video.mode = mode;
        p.video.quality = quality;
        p.video.bitrateKbps = kbps;
        p.video.tenBit = tenBit;
        return p;
    };
    QVector<VideoPreset> list;
    list.append(make("small-files", "Small Files",
                     "HEVC, quality encoding. Keeps the file small.", 1920, 1080, 30,
                     Codec::HEVC, BitrateMode::Quality, QualityPreset::SmallFiles, 6000, false));
    list.append(make("balanced", "Balanced",
                     "1080p60, hardware encoding when available.", 1920, 1080, 60,
                     Codec::H264, BitrateMode::Quality, QualityPreset::Balanced, 12000, false));
    list.append(make("high-quality", "High Quality",
                     "1440p60 HEVC with a high quality target.", 2560, 1440, 60,
                     Codec::HEVC, BitrateMode::Quality, QualityPreset::HighQuality, 24000, false));
    list.append(make("4k60", "4K 60 FPS",
                     "4K at 60 FPS. Needs a 4K source or scaling.", 3840, 2160, 60,
                     Codec::HEVC, BitrateMode::Quality, QualityPreset::HighQuality, 45000, false));
    list.append(make("4k120", "4K 120 FPS",
                     "4K at 120 FPS. Only when the GPU and capture support it.", 3840, 2160, 120,
                     Codec::HEVC, BitrateMode::Quality, QualityPreset::Balanced,
                     0, false));
    return list;
}

QVector<VideoPreset> builtInRecordingProfiles()
{
    auto make = [](const char *id, const char *name, const char *note, int w, int h, int fps,
                   Codec codec, BitrateMode mode, QualityPreset quality, int kbps) {
        VideoPreset p;
        p.id = QString::fromLatin1(id);
        p.name = QString::fromLatin1(name);
        p.note = QString::fromLatin1(note);
        p.builtin = true;
        p.video.width = w;
        p.video.height = h;
        p.video.fps = fps;
        p.video.codec = codec;
        p.video.mode = mode;
        p.video.quality = quality;
        p.video.bitrateKbps = kbps;
        p.video.recordCursor = true;
        return p;
    };
    return {
        make("rec-4k120-hevc", "4K 120 FPS HEVC",
             "3840x2160 at 120 FPS, HEVC, balanced quality. Needs NVENC HEVC 4K120 support.",
             3840, 2160, 120, Codec::HEVC, BitrateMode::Quality, QualityPreset::Balanced, 0),
        make("rec-4k60-hevc", "4K 60 FPS HEVC",
             "3840x2160 at 60 FPS, HEVC, high quality.",
             3840, 2160, 60, Codec::HEVC, BitrateMode::Quality, QualityPreset::HighQuality, 45000),
        make("rec-1080p60", "1080p 60 FPS",
             "1920x1080 at 60 FPS, H.264, balanced quality.",
             1920, 1080, 60, Codec::H264, BitrateMode::Quality, QualityPreset::Balanced, 12000),
        make("rec-small-file", "Small File Recording",
             "1920x1080 at 30 FPS, HEVC, quality mode for small files.",
             1920, 1080, 30, Codec::HEVC, BitrateMode::Quality, QualityPreset::SmallFiles, 6000),
    };
}

const VideoPreset *findVideoPreset(const QVector<VideoPreset> &custom, const QString &idOrName)
{
    const QString key = idOrName.trimmed();
    if (key.isEmpty())
        return nullptr;
    for (const VideoPreset &p : custom) {
        if (p.id.compare(key, Qt::CaseInsensitive) == 0
            || p.name.compare(key, Qt::CaseInsensitive) == 0)
            return &p;
    }
    static const QVector<VideoPreset> builtins = builtInVideoPresets();
    for (const VideoPreset &p : builtins) {
        if (p.id.compare(key, Qt::CaseInsensitive) == 0
            || p.name.compare(key, Qt::CaseInsensitive) == 0)
            return &p;
    }
    return nullptr;
}

QVector<VrProfile> builtInVrProfiles()
{
    auto make = [](const char *id, const char *name, const char *note,
                   int width, int height, int fps, Codec codec, QualityPreset quality,
                   int bitrateKbps) {
        VrProfile p;
        p.id = QString::fromLatin1(id);
        p.name = QString::fromLatin1(name);
        p.note = QString::fromLatin1(note);
        p.builtin = true;
        p.captureMode = QStringLiteral("mirror");
        p.video.width = width;
        p.video.height = height;
        p.video.fps = fps;
        p.video.codec = codec;
        p.video.mode = BitrateMode::Quality;
        p.video.quality = quality;
        p.video.bitrateKbps = bitrateKbps;
        p.video.keyframeSeconds = 2;
        p.video.scaling = QStringLiteral("bilinear");
        return p;
    };
    return {
        make("vr-1080p60-h264", "VR 1080p60 H.264",
             "Mirror recording at 1080p 60 FPS with H.264.",
             1920, 1080, 60, Codec::H264, QualityPreset::Balanced, 12000),
        make("vr-1440p60-hevc", "VR 1440p60 HEVC",
             "Default VR mirror profile: 1440p 60 FPS HEVC with quality-based encoding.",
             2560, 1440, 60, Codec::HEVC, QualityPreset::HighQuality, 24000),
        make("vr-4k60-hevc", "VR 4K60 HEVC",
             "4K 60 FPS HEVC. Needs a 4K source for native detail; smaller mirrors are upscaled.",
             3840, 2160, 60, Codec::HEVC, QualityPreset::HighQuality, 45000),
        make("vr-4k120-hevc", "VR 4K120 HEVC",
             "4K 120 FPS HEVC for recording and streaming together. Needs NVENC HEVC 4K 120 support.",
             3840, 2160, 120, Codec::HEVC, QualityPreset::HighQuality, 80000),
    };
}

const VrProfile *findVrProfile(const QVector<VrProfile> &custom, const QString &idOrName)
{
    const QString key = idOrName.trimmed();
    if (key.isEmpty())
        return nullptr;
    for (const VrProfile &p : custom) {
        if (p.id.compare(key, Qt::CaseInsensitive) == 0
            || p.name.compare(key, Qt::CaseInsensitive) == 0)
            return &p;
    }
    static const QVector<VrProfile> builtins = builtInVrProfiles();
    for (const VrProfile &p : builtins) {
        if (p.id.compare(key, Qt::CaseInsensitive) == 0
            || p.name.compare(key, Qt::CaseInsensitive) == 0)
            return &p;
    }
    return nullptr;
}

QString recordingBaseName(const AppSettings &s, const VideoSettings &v, const QDateTime &dt)
{
    QString t = s.filenameTemplate.trimmed();
    if (t.isEmpty())
        t = QStringLiteral("{date}_{time}");
    const QString date = dt.toString(s.dateFormat.isEmpty()
                                          ? QStringLiteral("yyyy-MM-dd") : s.dateFormat);
    const QString time = dt.toString(s.timeFormat.isEmpty()
                                          ? QStringLiteral("HH-mm-ss") : s.timeFormat);
    t.replace(QStringLiteral("{date}"), date);
    t.replace(QStringLiteral("{time}"), time);
    t.replace(QStringLiteral("{codec}"), v.codec == Codec::HEVC ? QStringLiteral("HEVC")
                                                                 : QStringLiteral("H264"));
    t.replace(QStringLiteral("{resolution}"), QStringLiteral("%1x%2").arg(v.width).arg(v.height));
    t.replace(QStringLiteral("{fps}"), QString::number(v.fps));
    // A filename template is a name, not a path. Drop separators and the
    // characters that are not portable between file systems.
    t.remove(QLatin1Char('/'));
    t.remove(QLatin1Char('\\'));
    t.remove(QRegularExpression(QStringLiteral("[\\x00-\\x1f<>:\"|?*]")));
    t = t.simplified();
    while (t.endsWith(QLatin1Char('.')))
        t.chop(1);
    if (t.isEmpty())
        t = QStringLiteral("Recording");
    return t;
}

QString streamProviderName(StreamProvider p)
{
    switch (p) {
    case StreamProvider::YouTube: return QStringLiteral("YouTube");
    case StreamProvider::Twitch: return QStringLiteral("Twitch");
    case StreamProvider::Custom: return QStringLiteral("Custom RTMP");
    }
    return {};
}

QString streamProviderUrl(StreamProvider p)
{
    switch (p) {
    case StreamProvider::YouTube: return QStringLiteral("rtmp://a.rtmp.youtube.com/live2");
    case StreamProvider::Twitch: return QStringLiteral("rtmp://live.twitch.tv/app");
    case StreamProvider::Custom: return {};
    }
    return {};
}

int providerMaxKbps(StreamProvider p)
{
    switch (p) {
    case StreamProvider::YouTube: return 51000;
    case StreamProvider::Twitch: return 8500;
    case StreamProvider::Custom: return 200000;
    }
    return 51000;
}

QVector<StreamServer> streamServers(StreamProvider p)
{
    switch (p) {
    case StreamProvider::YouTube:
        return {
            {QStringLiteral("YouTube RTMPS (primary)"),
             QStringLiteral("rtmps://a.rtmp.youtube.com:443/live2"), false, false},
            {QStringLiteral("YouTube RTMPS (backup)"),
             QStringLiteral("rtmps://b.rtmp.youtube.com:443/live2?backup=1"), false, true},
            {QStringLiteral("YouTube RTMP (legacy)"),
             QStringLiteral("rtmp://a.rtmp.youtube.com/live2"), false, false},
            {QStringLiteral("YouTube RTMP (legacy backup)"),
             QStringLiteral("rtmp://b.rtmp.youtube.com/live2?backup=1"), false, true},
        };
    case StreamProvider::Twitch:
        return {
            {QStringLiteral("Twitch RTMPS (recommended)"),
             QStringLiteral("rtmps://live.twitch.tv:443/app"), false, false},
            {QStringLiteral("Twitch RTMP"),
             QStringLiteral("rtmp://live.twitch.tv/app"), false, false},
            {QStringLiteral("Twitch RTMPS (restricted content)"),
             QStringLiteral("rtmps://live-restricted.twitch.tv:443/app"), false, false},
            {QStringLiteral("Twitch RTMP (restricted content)"),
             QStringLiteral("rtmp://live-restricted.twitch.tv/app"), false, false},
        };
    case StreamProvider::Custom:
        return {};
    }
    return {};
}

QVector<VideoPreset> builtInStreamPresets()
{
    auto preset = [](const QString &id, const QString &name, int w, int h, int fps, int kbps,
                     const QString &note) {
        VideoPreset p;
        p.id = id;
        p.name = name;
        p.builtin = true;
        p.note = note;
        p.video = streamDefaults();
        p.video.width = w;
        p.video.height = h;
        p.video.fps = fps;
        p.video.codec = Codec::H264;
        p.video.mode = BitrateMode::Cbr;
        p.video.bitrateKbps = kbps;
        p.video.minBitrateKbps = 0;
        p.video.maxBitrateKbps = 0;
        p.video.keyframeSeconds = 2;
        return p;
    };
    return {
        preset(QStringLiteral("stream-youtube-1080p60"), QStringLiteral("YouTube 1080p60"),
               1920, 1080, 60, 9000, QStringLiteral("H.264 CBR. For YouTube Live; 9 Mbit/s.")),
        preset(QStringLiteral("stream-youtube-1440p60"), QStringLiteral("YouTube 1440p60"),
               2560, 1440, 60, 18000, QStringLiteral("H.264 CBR. For YouTube Live; 18 Mbit/s.")),
        preset(QStringLiteral("stream-youtube-4k60"), QStringLiteral("YouTube 4K60"),
               3840, 2160, 60, 40000, QStringLiteral("H.264 CBR. Needs an encoder that supports 4K60; 40 Mbit/s.")),
        preset(QStringLiteral("stream-twitch-1080p60"), QStringLiteral("Twitch 1080p60"),
               1920, 1080, 60, 6000, QStringLiteral("H.264 CBR. Fits Twitch's 8500 kbit/s limit.")),
        preset(QStringLiteral("stream-custom-rtmp"), QStringLiteral("Custom RTMP"),
               1920, 1080, 60, 6000, QStringLiteral("H.264 CBR baseline for any RTMP/RTMPS server.")),
        preset(QStringLiteral("stream-low-bandwidth"), QStringLiteral("Low bandwidth"),
               1280, 720, 30, 2500, QStringLiteral("720p30 H.264 CBR for limited upload capacity.")),
    };
}

QVector<CombinedProfile> builtInCombinedProfiles()
{
    CombinedProfile vr;
    vr.id = QStringLiteral("vr-youtube-streaming");
    vr.name = QStringLiteral("VR Recording + YouTube Streaming");
    vr.note = QStringLiteral("Record 4K 120 FPS HEVC while streaming YouTube 1440p60 H.264. "
                             "Recording keeps Roblox and Discord; streaming keeps Roblox only. "
                             "Both include the microphone.");
    vr.recordingProfileId = QStringLiteral("rec-4k120-hevc");
    vr.streamingProfileId = QStringLiteral("stream-youtube-1440p60");
    vr.configureVr = true;
    vr.configureAudio = true;
    vr.desktopAudioEnabled = false;
    vr.recordingAppsIncluded = {QStringLiteral("Roblox"), QStringLiteral("Discord")};
    vr.recordingAppsExcluded = {QStringLiteral("Browser")};
    vr.streamingAppsIncluded = {QStringLiteral("Roblox")};
    vr.streamingAppsExcluded = {QStringLiteral("Discord"), QStringLiteral("Browser")};
    vr.configureDestination = true;
    vr.provider = StreamProvider::YouTube;

    CombinedProfile yt1080;
    yt1080.id = QStringLiteral("4k120-youtube-1080p60");
    yt1080.name = QStringLiteral("4K120 Recording + YouTube 1080p60");
    yt1080.note = QStringLiteral("Quality-first 4K 120 FPS HEVC recording with a 1080p60 H.264 "
                                 "YouTube stream.");
    yt1080.recordingProfileId = QStringLiteral("rec-4k120-hevc");
    yt1080.streamingProfileId = QStringLiteral("stream-youtube-1080p60");
    yt1080.configureDestination = true;
    yt1080.provider = StreamProvider::YouTube;

    CombinedProfile twitch;
    twitch.id = QStringLiteral("4k60-twitch-1080p60");
    twitch.name = QStringLiteral("4K60 Recording + Twitch 1080p60");
    twitch.note = QStringLiteral("4K 60 FPS HEVC recording with a 1080p60 H.264 Twitch stream.");
    twitch.recordingProfileId = QStringLiteral("rec-4k60-hevc");
    twitch.streamingProfileId = QStringLiteral("stream-twitch-1080p60");
    twitch.configureDestination = true;
    twitch.provider = StreamProvider::Twitch;

    CombinedProfile low;
    low.id = QStringLiteral("1080p60-low-bandwidth");
    low.name = QStringLiteral("1080p60 Recording + Low Bandwidth Streaming");
    low.note = QStringLiteral("Full quality 1080p60 recording with a 720p30 low-bandwidth stream. "
                              "Keeps the active streaming destination.");
    low.recordingProfileId = QStringLiteral("rec-1080p60");
    low.streamingProfileId = QStringLiteral("stream-low-bandwidth");
    return {vr, yt1080, twitch, low};
}

const CombinedProfile *findCombinedProfile(const QString &idOrName)
{
    const QString needle = idOrName.trimmed();
    if (needle.isEmpty())
        return nullptr;
    static const QVector<CombinedProfile> builtins = builtInCombinedProfiles();
    for (const CombinedProfile &p : builtins)
        if (p.id.compare(needle, Qt::CaseInsensitive) == 0
            || p.name.compare(needle, Qt::CaseInsensitive) == 0)
            return &p;
    return nullptr;
}

const VideoPreset *findStreamPreset(const QVector<VideoPreset> &custom, const QString &idOrName)
{
    const QString needle = idOrName.trimmed();
    if (needle.isEmpty())
        return nullptr;
    for (const VideoPreset &p : custom)
        if (p.id.compare(needle, Qt::CaseInsensitive) == 0
            || p.name.compare(needle, Qt::CaseInsensitive) == 0)
            return &p;
    static const QVector<VideoPreset> builtins = builtInStreamPresets();
    for (const VideoPreset &p : builtins)
        if (p.id.compare(needle, Qt::CaseInsensitive) == 0
            || p.name.compare(needle, Qt::CaseInsensitive) == 0)
            return &p;
    return nullptr;
}

QString cleanStreamDestinationId(const QString &raw)
{
    QString id = raw.trimmed().toLower();
    id.replace(QRegularExpression(QStringLiteral("[^a-z0-9_-]+")), QStringLiteral("-"));
    while (id.startsWith(QLatin1Char('-')) || id.startsWith(QLatin1Char('_')))
        id.remove(0, 1);
    while (id.endsWith(QLatin1Char('-')) || id.endsWith(QLatin1Char('_')))
        id.chop(1);
    if (id.isEmpty())
        id = QStringLiteral("destination");
    return id.left(48);
}

StreamDestination *findStreamDestination(StreamSettings &s, const QString &idOrName)
{
    const QString needle = idOrName.trimmed();
    for (StreamDestination &d : s.destinations)
        if (d.id.compare(needle, Qt::CaseInsensitive) == 0)
            return &d;
    if (needle.isEmpty()) {
        for (StreamDestination &d : s.destinations)
            if (d.id == s.activeDestinationId)
                return &d;
        return s.destinations.isEmpty() ? nullptr : &s.destinations.first();
    }
    for (StreamDestination &d : s.destinations)
        if (d.name.compare(needle, Qt::CaseInsensitive) == 0)
            return &d;
    return nullptr;
}

const StreamDestination *findStreamDestination(const StreamSettings &s, const QString &idOrName)
{
    return findStreamDestination(const_cast<StreamSettings &>(s), idOrName);
}

StreamDestination *activeStreamDestination(StreamSettings &s)
{
    for (StreamDestination &d : s.destinations)
        if (d.id == s.activeDestinationId)
            return &d;
    return s.destinations.isEmpty() ? nullptr : &s.destinations.first();
}

const StreamDestination *activeStreamDestination(const StreamSettings &s)
{
    return activeStreamDestination(const_cast<StreamSettings &>(s));
}

void syncStreamFromActive(StreamSettings &s)
{
    const StreamDestination *d = activeStreamDestination(s);
    if (!d)
        return;
    s.activeDestinationId = d->id;
    s.provider = d->provider;
    s.serverUrl = d->serverUrl;
    s.streamKey = d->streamKey;
}

void syncActiveFromStream(StreamSettings &s)
{
    StreamDestination *d = activeStreamDestination(s);
    if (!d)
        return;
    d->provider = s.provider;
    d->serverUrl = s.serverUrl;
    d->streamKey = s.streamKey;
}

void ensureStreamDestinations(StreamSettings &s)
{
    auto makeDefault = [](const QString &id, const QString &name, StreamProvider provider) {
        StreamDestination d;
        d.id = id;
        d.name = name;
        d.provider = provider;
        const QVector<StreamServer> servers = streamServers(provider);
        if (!servers.isEmpty())
            d.serverUrl = servers.first().url;
        return d;
    };
    if (s.destinations.isEmpty()) {
        // Migrate the old single-destination config when it had user data.
        const bool hasLegacy = !s.streamKey.trimmed().isEmpty()
                               || (s.provider == StreamProvider::Custom && !s.serverUrl.trimmed().isEmpty());
        StreamDestination yt = makeDefault(QStringLiteral("youtube"), QStringLiteral("YouTube Live"),
                                           StreamProvider::YouTube);
        StreamDestination tw = makeDefault(QStringLiteral("twitch"), QStringLiteral("Twitch"),
                                           StreamProvider::Twitch);
        QString wantedId = QStringLiteral("youtube");
        if (!hasLegacy) {
            s.destinations = {yt, tw};
            s.activeDestinationId = wantedId;
            syncStreamFromActive(s);
            return;
        }
        StreamDestination legacy;
        legacy.id = cleanStreamDestinationId(streamProviderName(s.provider));
        if (s.provider == StreamProvider::YouTube)
            legacy.id = QStringLiteral("youtube-custom");
        if (s.provider == StreamProvider::Twitch)
            legacy.id = QStringLiteral("twitch-custom");
        if (s.provider == StreamProvider::Custom)
            legacy.id = QStringLiteral("custom");
        legacy.name = s.provider == StreamProvider::Custom ? QStringLiteral("Custom RTMP")
                                                           : streamProviderName(s.provider);
        legacy.provider = s.provider;
        legacy.serverUrl = s.serverUrl.trimmed();
        legacy.streamKey = s.streamKey.trimmed();
        wantedId = legacy.id;
        if (s.provider == StreamProvider::YouTube) {
            yt.streamKey = legacy.streamKey;
            if (!legacy.serverUrl.isEmpty())
                yt.serverUrl = legacy.serverUrl;
            s.destinations = {yt, tw};
            wantedId = yt.id;
        } else if (s.provider == StreamProvider::Twitch) {
            tw.streamKey = legacy.streamKey;
            if (!legacy.serverUrl.isEmpty())
                tw.serverUrl = legacy.serverUrl;
            s.destinations = {yt, tw};
            wantedId = tw.id;
        } else {
            s.destinations = {yt, legacy, tw};
        }
        s.activeDestinationId = wantedId;
        syncStreamFromActive(s);
        return;
    }
    QStringList seen;
    QVector<StreamDestination> fixed;
    for (StreamDestination d : s.destinations) {
        d.id = cleanStreamDestinationId(d.id.isEmpty() ? d.name : d.id);
        while (seen.contains(d.id))
            d.id += QStringLiteral("-2");
        seen.append(d.id);
        d.name = d.name.trimmed();
        if (d.name.isEmpty())
            d.name = streamProviderName(d.provider);
        d.serverUrl = d.serverUrl.trimmed();
        d.streamKey = d.streamKey.trimmed();
        if (d.provider != StreamProvider::Custom && d.serverUrl.isEmpty()) {
            const QVector<StreamServer> servers = streamServers(d.provider);
            if (!servers.isEmpty())
                d.serverUrl = servers.first().url;
        }
        fixed.append(d);
    }
    s.destinations = fixed;
    bool activeFound = false;
    for (const StreamDestination &d : s.destinations)
        if (d.id == s.activeDestinationId)
            activeFound = true;
    if (!activeFound)
        s.activeDestinationId = s.destinations.first().id;
}

QString trackListLabel(const TrackSelection &t)
{
    QStringList parts;
    if (t.desktop)
        parts << QStringLiteral("Desktop");
    if (t.mic)
        parts << QStringLiteral("Mic");
    if (t.apps)
        parts << QStringLiteral("Apps");
    return parts.isEmpty() ? QStringLiteral("Silent") : parts.join(QStringLiteral(" + "));
}

QString audioChannelKey(bool desktop, bool mic, const QString &appNode)
{
    if (desktop)
        return QStringLiteral("desktop");
    if (mic)
        return QStringLiteral("mic");
    return QStringLiteral("app:") + appNode;
}

QString appRoutingModeName(AppRoutingMode m)
{
    switch (m) {
    case AppRoutingMode::IncludeSelected: return QStringLiteral("include_selected");
    case AppRoutingMode::ExcludeSelected: return QStringLiteral("exclude_selected");
    case AppRoutingMode::CaptureAll: return QStringLiteral("capture_all");
    }
    return QStringLiteral("exclude_selected");
}

bool appRoutingModeFromName(const QString &name, AppRoutingMode *mode)
{
    const QString key = name.trimmed().toLower();
    if (key == QStringLiteral("include_selected") || key == QStringLiteral("include")
        || key == QStringLiteral("only_selected")) {
        if (mode) *mode = AppRoutingMode::IncludeSelected;
        return true;
    }
    if (key == QStringLiteral("exclude_selected") || key == QStringLiteral("exclude")
        || key == QStringLiteral("all_except")) {
        if (mode) *mode = AppRoutingMode::ExcludeSelected;
        return true;
    }
    if (key == QStringLiteral("capture_all") || key == QStringLiteral("all")
        || key == QStringLiteral("all_applications")) {
        if (mode) *mode = AppRoutingMode::CaptureAll;
        return true;
    }
    return false;
}

bool validateAudioQuality(const AudioProfile &p, bool recording, QString *error)
{
    auto bad = [error](const QString &message) {
        if (error) *error = message;
        return false;
    };
    const QString codec = p.audioCodec.trimmed().toLower();
    if (codec != QStringLiteral("aac") && codec != QStringLiteral("opus"))
        return bad(QStringLiteral("Audio codec must be aac or opus."));
    if (p.audioSampleRate != 44100 && p.audioSampleRate != 48000)
        return bad(QStringLiteral("Audio sample rate must be 44100 or 48000 Hz."));
    if (codec == QStringLiteral("opus") && p.audioSampleRate != 48000)
        return bad(QStringLiteral("Opus supports 48 kHz only. Use 48 kHz or AAC for 44.1 kHz."));
    if (p.audioChannels != 1 && p.audioChannels != 2)
        return bad(QStringLiteral("Audio channels must be 1 (mono) or 2 (stereo)."));
    const int minKbps = codec == QStringLiteral("opus") ? 16 : 32;
    if (p.audioBitrateKbps < minKbps || p.audioBitrateKbps > 512)
        return bad(QStringLiteral("Audio bitrate must be between %1 and 512 kbit/s for %2.")
                       .arg(minKbps)
                       .arg(codec == QStringLiteral("opus") ? QStringLiteral("Opus")
                                                            : QStringLiteral("AAC")));
    Q_UNUSED(recording);
    return true;
}

const AppSelection *findAppSelection(const AudioProfile &p, const QString &appName,
                                     const QString &nodeName, const QString &appId)
{
    for (const AppSelection &s : p.apps) {
        if (!nodeName.isEmpty() && s.nodeName == nodeName)
            return &s;
    }
    if (!appId.isEmpty()) {
        for (const AppSelection &s : p.apps) {
            if (!s.appId.isEmpty() && s.appId.compare(appId, Qt::CaseInsensitive) == 0)
                return &s;
        }
    }
    if (!appName.isEmpty()) {
        for (const AppSelection &s : p.apps) {
            if (s.appName.compare(appName, Qt::CaseInsensitive) == 0)
                return &s;
        }
    }
    return nullptr;
}

bool appIncludedInProfile(const AudioProfile &p, const QString &appName, const QString &nodeName,
                          double *volume, bool *muted, const QString &appId)
{
    const AppSelection *sel = findAppSelection(p, appName, nodeName, appId);
    AppRoutingMode mode = p.appMode;
    // Keep the legacy appsFollowDefault flag working for tests and old profiles.
    if (!p.appsFollowDefault && mode == AppRoutingMode::ExcludeSelected)
        mode = AppRoutingMode::IncludeSelected;
    bool included = false;
    if (mode == AppRoutingMode::CaptureAll)
        included = true;
    else if (mode == AppRoutingMode::IncludeSelected)
        included = sel && sel->enabled;
    else
        included = !sel || sel->enabled;
    if (volume)
        *volume = sel ? sel->volume : p.appsVolume;
    if (muted)
        *muted = p.appsMuted || (sel && sel->muted);
    return included;
}

void setAppSelection(AudioProfile &p, const QString &appName, const QString &nodeName,
                     const QString &display, bool enabled, double volume,
                     const QString &appId, const QString &icon, int processId)
{
    AppSelection *match = nullptr;
    for (AppSelection &s : p.apps) {
        if (!nodeName.isEmpty() && s.nodeName == nodeName) {
            match = &s;
            break;
        }
    }
    if (!match && !appId.isEmpty()) {
        for (AppSelection &s : p.apps) {
            if (!s.appId.isEmpty() && s.appId.compare(appId, Qt::CaseInsensitive) == 0) {
                match = &s;
                break;
            }
        }
    }
    if (!match && !appName.isEmpty()) {
        for (AppSelection &s : p.apps) {
            if (s.appName.compare(appName, Qt::CaseInsensitive) == 0) {
                match = &s;
                break;
            }
        }
    }
    if (match) {
        match->enabled = enabled;
        match->volume = std::clamp(volume, 0.0, 2.0);
        match->appName = appName.isEmpty() ? match->appName : appName;
        match->nodeName = nodeName.isEmpty() ? match->nodeName : nodeName;
        if (!display.isEmpty())
            match->display = display;
        if (!appId.isEmpty())
            match->appId = appId;
        if (!icon.isEmpty())
            match->icon = icon;
        if (processId > 0)
            match->processId = processId;
        return;
    }
    AppSelection s;
    s.appName = appName;
    s.nodeName = nodeName;
    s.display = display.isEmpty() ? appName : display;
    s.enabled = enabled;
    s.volume = std::clamp(volume, 0.0, 2.0);
    s.appId = appId;
    s.icon = icon;
    s.processId = processId;
    p.apps.append(s);
}

void setAppMuted(AudioProfile &p, const QString &appName, const QString &nodeName, bool muted,
                 const QString &appId, const QString &display)
{
    double volume = p.appsVolume;
    bool oldMuted = false;
    const AppSelection *sel = findAppSelection(p, appName, nodeName, appId);
    if (sel) {
        volume = sel->volume;
        oldMuted = sel->muted;
    }
    if (!sel || (sel->muted != muted)) {
        const bool enabled = appIncludedInProfile(p, appName, nodeName, nullptr, nullptr, appId);
        setAppSelection(p, appName, nodeName, display, enabled, volume, appId);
        for (AppSelection &s : p.apps) {
            if ((!nodeName.isEmpty() && s.nodeName == nodeName)
                || (!appId.isEmpty() && !s.appId.isEmpty()
                    && s.appId.compare(appId, Qt::CaseInsensitive) == 0)
                || (!appName.isEmpty() && s.appName.compare(appName, Qt::CaseInsensitive) == 0)) {
                s.muted = muted;
                return;
            }
        }
    }
    Q_UNUSED(oldMuted);
}

void setAppVolume(AudioProfile &p, const QString &appName, const QString &nodeName, double volume,
                  const QString &appId, const QString &display)
{
    double oldVolume = 1.0;
    bool muted = false;
    const AppSelection *sel = findAppSelection(p, appName, nodeName, appId);
    const bool enabled = appIncludedInProfile(p, appName, nodeName, &oldVolume, &muted, appId);
    setAppSelection(p, appName, nodeName, display, enabled, std::clamp(volume, 0.0, 2.0), appId);
    for (AppSelection &s : p.apps) {
        if ((!nodeName.isEmpty() && s.nodeName == nodeName)
            || (!appId.isEmpty() && !s.appId.isEmpty()
                && s.appId.compare(appId, Qt::CaseInsensitive) == 0)
            || (!appName.isEmpty() && s.appName.compare(appName, Qt::CaseInsensitive) == 0)) {
            s.muted = muted;
            return;
        }
    }
}

void applyOutputAudioAppRules(AudioProfile &p, const QStringList &included,
                              const QStringList &excluded)
{
    p.appsEnabled = true;
    p.appMode = AppRoutingMode::ExcludeSelected;
    p.appsFollowDefault = true;
    p.appsMuted = false;
    for (AppSelection &s : p.apps) {
        s.enabled = true;
        s.muted = false;
    }
    auto apply = [&p](const QString &nameIn, bool enabled) {
        const QString name = nameIn.trimmed();
        if (name.isEmpty())
            return;
        double volume = p.appsVolume;
        if (const AppSelection *existing = findAppSelection(p, name, QString()))
            volume = existing->volume;
        setAppSelection(p, name, QString(), name, enabled, volume);
        for (AppSelection &s : p.apps) {
            if (s.appName.compare(name, Qt::CaseInsensitive) == 0)
                s.enabled = enabled;
        }
    };
    for (const QString &name : included)
        apply(name, true);
    for (const QString &name : excluded)
        apply(name, false);
}

void AppSettings::sanitize()
{
    version = 3;
    auto safeOptions = [](const QString &raw) {
        // A custom option is only a picture option. Rate control, pixel format
        // and preset stay under Nebula's control so a saved preset cannot
        // create an unplayable file.
        static const QStringList allowed{
            QStringLiteral("tune"), QStringLiteral("profile"), QStringLiteral("level"),
            QStringLiteral("bf"), QStringLiteral("b-pyramid"), QStringLiteral("refs"),
            QStringLiteral("spatial-aq"), QStringLiteral("aq-strength"),
            QStringLiteral("rc-lookahead"), QStringLiteral("multipass"),
            QStringLiteral("qcomp"), QStringLiteral("deblock")};
        QStringList kept;
        const QStringList parts = raw.split(QLatin1Char(';'), Qt::SkipEmptyParts);
        for (const QString &part : parts) {
            const int eq = part.indexOf(QLatin1Char('='));
            if (eq <= 0)
                continue;
            const QString key = part.left(eq).trimmed().toLower();
            const QString value = part.mid(eq + 1).trimmed();
            if (!allowed.contains(key) || value.isEmpty() || value.size() > 40)
                continue;
            static const QRegularExpression ok(QStringLiteral("^[A-Za-z0-9._:+-]+$"));
            if (!ok.match(value).hasMatch())
                continue;
            kept << key + QLatin1Char('=') + value;
        }
        return kept.join(QLatin1Char(';'));
    };
    auto fixVideo = [&safeOptions](VideoSettings &v) {
        v.width = std::clamp(v.width, 320, 7680);
        v.height = std::clamp(v.height, 240, 4320);
        // even dimensions are required by all 4:2:0 encoders
        v.width &= ~1;
        v.height &= ~1;
        v.mode = BitrateMode(std::clamp(int(v.mode), 0, 4));
        v.quality = QualityPreset(std::clamp(int(v.quality), 0, 3));
        v.fps = std::clamp(v.fps, 1, 240);
        if (v.codec == Codec::H264 && v.tenBit) {
            // NVENC and x264 do not offer 10-bit H.264 here: keep the user's
            // intent but record 8-bit instead of silently failing at start.
            v.tenBit = false;
        }
        v.bitrateKbps = std::clamp(v.bitrateKbps, 500, 200000);
        if (v.minBitrateKbps > 0)
            v.minBitrateKbps = std::clamp(v.minBitrateKbps, 100, 200000);
        if (v.maxBitrateKbps > 0)
            v.maxBitrateKbps = std::clamp(v.maxBitrateKbps, 100, 250000);
        if (v.minBitrateKbps > 0 && v.maxBitrateKbps > 0 && v.minBitrateKbps > v.maxBitrateKbps)
            std::swap(v.minBitrateKbps, v.maxBitrateKbps);
        if (v.minBitrateKbps > 0 && v.bitrateKbps < v.minBitrateKbps)
            v.bitrateKbps = v.minBitrateKbps;
        if (v.maxBitrateKbps > 0 && v.bitrateKbps > v.maxBitrateKbps)
            v.bitrateKbps = v.maxBitrateKbps;
        v.keyframeSeconds = std::clamp(v.keyframeSeconds, 1, 10);
        if (v.maxFileSizeMb != 0)
            v.maxFileSizeMb = std::clamp(v.maxFileSizeMb, 16, 1024 * 512);
        if (v.colorFormat != QStringLiteral("yuv420p") && v.colorFormat != QStringLiteral("p010le")
            && v.colorFormat != QStringLiteral("yuv420p10le"))
            v.colorFormat.clear();
        if (v.colorFormat == QStringLiteral("p010le"))
            v.tenBit = true;
        if (v.colorFormat == QStringLiteral("yuv420p"))
            v.tenBit = false;
        if (v.tenBit)
            v.colorFormat = QStringLiteral("p010le");
        static const QStringList scales{QStringLiteral("nearest"), QStringLiteral("bilinear"),
                                        QStringLiteral("bicubic"), QStringLiteral("lanczos")};
        v.scaling = v.scaling.toLower();
        if (!scales.contains(v.scaling))
            v.scaling = QStringLiteral("bilinear");
        static const QStringList nvencPresets{QString(), QStringLiteral("p1"), QStringLiteral("p2"),
                                             QStringLiteral("p3"), QStringLiteral("p4"),
                                             QStringLiteral("p5"), QStringLiteral("p6"),
                                             QStringLiteral("p7")};
        static const QStringList cpuPresets{QString(), QStringLiteral("ultrafast"),
                                           QStringLiteral("superfast"), QStringLiteral("veryfast"),
                                           QStringLiteral("faster"), QStringLiteral("fast"),
                                           QStringLiteral("medium"), QStringLiteral("slow"),
                                           QStringLiteral("slower"), QStringLiteral("veryslow")};
        v.encoderPreset = v.encoderPreset.trimmed().toLower();
        if (!nvencPresets.contains(v.encoderPreset) && !cpuPresets.contains(v.encoderPreset))
            v.encoderPreset.clear();
        v.customOptions = safeOptions(v.customOptions);
        v.cropLeft = std::clamp(v.cropLeft, 0, 45);
        v.cropRight = std::clamp(v.cropRight, 0, 45);
        v.cropTop = std::clamp(v.cropTop, 0, 45);
        v.cropBottom = std::clamp(v.cropBottom, 0, 45);
        if (v.cropLeft + v.cropRight > 90)
            v.cropRight = std::max(0, 90 - v.cropLeft);
        if (v.cropTop + v.cropBottom > 90)
            v.cropBottom = std::max(0, 90 - v.cropTop);
        static const QStringList aspects{QStringLiteral("source"), QStringLiteral("16:9"),
                                         QStringLiteral("16:10"), QStringLiteral("4:3"),
                                         QStringLiteral("1:1"), QStringLiteral("21:9")};
        v.aspectRatio = v.aspectRatio.trimmed().toLower();
        if (!aspects.contains(v.aspectRatio))
            v.aspectRatio = QStringLiteral("source");
    };
    auto fixAudio = [](AudioProfile &a, bool tracksAllowed) {
        a.micVolume = std::clamp(a.micVolume, 0.0, 2.0);
        a.micMonitorVolume = std::clamp(a.micMonitorVolume, 0.0, 2.0);
        a.micGainDb = std::clamp(a.micGainDb, -24.0, 24.0);
        a.micNoiseGateThresholdDb = std::clamp(a.micNoiseGateThresholdDb, -80.0, 0.0);
        a.micCompressorThresholdDb = std::clamp(a.micCompressorThresholdDb, -60.0, 0.0);
        a.micCompressorRatio = std::clamp(a.micCompressorRatio, 1.0, 20.0);
        a.micChannel = a.micChannel.trimmed().toLower();
        if (a.micChannel != QStringLiteral("stereo") && a.micChannel != QStringLiteral("mono")
            && a.micChannel != QStringLiteral("left") && a.micChannel != QStringLiteral("right"))
            a.micChannel = QStringLiteral("stereo");
        a.desktopVolume = std::clamp(a.desktopVolume, 0.0, 2.0);
        a.appsVolume = std::clamp(a.appsVolume, 0.0, 2.0);
        QStringList cleanedMics;
        for (const QString &m : a.extraMics) {
            const QString node = m.trimmed();
            if (!node.isEmpty() && node != a.micNode && !cleanedMics.contains(node))
                cleanedMics.append(node);
        }
        a.extraMics = cleanedMics;
        if (a.appMode != AppRoutingMode::IncludeSelected && a.appMode != AppRoutingMode::ExcludeSelected
            && a.appMode != AppRoutingMode::CaptureAll)
            a.appMode = AppRoutingMode::ExcludeSelected;
        // Legacy boolean and the explicit mode always describe the same setting.
        if (!a.appsFollowDefault && a.appMode == AppRoutingMode::ExcludeSelected)
            a.appMode = AppRoutingMode::IncludeSelected;
        a.appsFollowDefault = a.appMode != AppRoutingMode::IncludeSelected;
        a.audioCodec = a.audioCodec.trimmed().toLower();
        if (a.audioCodec != QStringLiteral("aac") && a.audioCodec != QStringLiteral("opus"))
            a.audioCodec = QStringLiteral("aac");
        if (a.audioSampleRate != 44100 && a.audioSampleRate != 48000)
            a.audioSampleRate = 48000;
        if (a.audioCodec == QStringLiteral("opus") && a.audioSampleRate != 48000)
            a.audioSampleRate = 48000;
        if (a.audioChannels != 1 && a.audioChannels != 2)
            a.audioChannels = 2;
        const int minKbps = a.audioCodec == QStringLiteral("opus") ? 16 : 32;
        a.audioBitrateKbps = std::clamp(a.audioBitrateKbps, minKbps, 512);
        for (AppSelection &s : a.apps) {
            s.volume = std::clamp(s.volume, 0.0, 2.0);
            s.appName = s.appName.trimmed();
            s.display = s.display.trimmed().isEmpty() ? s.appName : s.display.trimmed();
            s.appId = s.appId.trimmed();
            s.processId = std::max(0, s.processId);
        }
        if (!tracksAllowed) {
            a.trackCount = 1;
            a.tracks[0] = {true, true, true};
        }
        a.trackCount = std::clamp(a.trackCount, 1, 4);
        if (a.tracks.size() != 4)
            a.tracks.resize(4);
        bool any = false;
        for (int i = 0; i < a.trackCount; ++i) {
            TrackSelection &t = a.tracks[i];
            t.name = t.name.trimmed().left(48);
            t.volume = std::clamp(t.volume, 0.0, 2.0);
            QStringList cleaned;
            for (const QString &n : t.appNames) {
                const QString v = n.trimmed();
                if (!v.isEmpty() && !cleaned.contains(v, Qt::CaseInsensitive))
                    cleaned.append(v);
            }
            t.appNames = cleaned;
            if (t.enabled && (t.desktop || t.mic || t.apps || !t.appNames.isEmpty()))
                any = true;
        }
        if (!any) {
            a.tracks[0] = {true, true, true};
            a.tracks[0].enabled = true;
        }
    };

    if (recordingsDir.trimmed().isEmpty())
        recordingsDir = defaultRecordingsDir();
    if (screenshotsDir.trimmed().isEmpty())
        screenshotsDir = defaultScreenshotsDir();
    if (container != QStringLiteral("mkv") && container != QStringLiteral("mp4"))
        container = QStringLiteral("mkv");
    if (container == QStringLiteral("mp4"))
        remuxToMp4 = false;

    filenameTemplate = filenameTemplate.trimmed();
    if (filenameTemplate.isEmpty())
        filenameTemplate = QStringLiteral("{date}_{time}");
    filenameTemplate.remove(QLatin1Char('/'));
    filenameTemplate.remove(QLatin1Char('\\'));
    if (dateFormat.trimmed().isEmpty())
        dateFormat = QStringLiteral("yyyy-MM-dd");
    if (timeFormat.trimmed().isEmpty())
        timeFormat = QStringLiteral("HH-mm-ss");
    lowSpaceWarningGb = std::clamp(lowSpaceWarningGb, 1, 1000);
    cleanupKeepDays = std::clamp(cleanupKeepDays, 1, 3650);

    fixVideo(recordingVideo);
    fixVideo(streamingVideo);
    fixVideo(vr.video);
    fixAudio(recordingAudio, true);
    fixAudio(streamingAudio, false);

    // User presets are copies. Drop unnamed or duplicate entries and keep the
    // stored video data inside the same bounds as the live settings.
    QVector<VideoPreset> fixed;
    for (VideoPreset p : customPresets) {
        p.name = p.name.trimmed();
        p.id = p.id.trimmed();
        if (p.name.isEmpty())
            continue;
        if (p.id.isEmpty())
            p.id = QStringLiteral("custom-") + p.name.toLower().replace(QRegularExpression(QStringLiteral("[^a-z0-9]+")), QStringLiteral("-"));
        bool duplicate = false;
        for (const VideoPreset &e : fixed)
            if (e.id == p.id)
                duplicate = true;
        if (duplicate)
            continue;
        p.builtin = false;
        fixVideo(p.video);
        fixed.append(p);
    }
    customPresets = fixed;

    QVector<VideoPreset> fixedStream;
    for (VideoPreset p : customStreamPresets) {
        p.name = p.name.trimmed();
        p.id = p.id.trimmed();
        if (p.name.isEmpty())
            continue;
        if (p.id.isEmpty())
            p.id = QStringLiteral("stream-custom-") + p.name.toLower().replace(QRegularExpression(QStringLiteral("[^a-z0-9]+")), QStringLiteral("-"));
        bool duplicate = false;
        for (const VideoPreset &e : fixedStream)
            if (e.id == p.id)
                duplicate = true;
        if (duplicate)
            continue;
        p.builtin = false;
        fixVideo(p.video);
        fixedStream.append(p);
    }
    customStreamPresets = fixedStream;

    ensureStreamDestinations(stream);
    stream.reconnectMaxAttempts = std::clamp(stream.reconnectMaxAttempts, 0, 50);
    stream.reconnectInitialDelayMs = std::clamp(stream.reconnectInitialDelayMs, 250, 60000);
    stream.reconnectMaxDelayMs = std::clamp(stream.reconnectMaxDelayMs, stream.reconnectInitialDelayMs, 300000);
    stream.autoBitrateMinKbps = std::clamp(stream.autoBitrateMinKbps, 300, 200000);
    stream.autoBitrateMaxKbps = std::clamp(stream.autoBitrateMaxKbps, 0, 200000);
    if (stream.autoBitrateMaxKbps > 0 && stream.autoBitrateMaxKbps < stream.autoBitrateMinKbps)
        stream.autoBitrateMaxKbps = stream.autoBitrateMinKbps;
    if (stream.serverUrl.trimmed().isEmpty() && stream.provider == StreamProvider::Custom)
        stream.serverUrl.clear();
    if (vr.profileName.isEmpty())
        vr.profileName = QStringLiteral("VR 1440p60 HEVC");
    if (vr.preferredProcess.isEmpty())
        vr.preferredProcess = QStringLiteral("wivrn-server");
    if (vr.captureMode != QStringLiteral("mirror") && vr.captureMode != QStringLiteral("direct")
        && vr.captureMode != QStringLiteral("stereo"))
        vr.captureMode = QStringLiteral("mirror");
    if (vr.activeProfileId.trimmed().isEmpty())
        vr.activeProfileId = QStringLiteral("vr-1440p60-hevc");
    vr.windowId = vr.windowId.trimmed();
    vr.windowClass = vr.windowClass.trimmed();
    vr.windowPid = std::max(0, vr.windowPid);
    vr.sourceWidth = std::max(0, vr.sourceWidth);
    vr.sourceHeight = std::max(0, vr.sourceHeight);
    if (vr.mirror.label.trimmed().isEmpty())
        vr.mirror.label = QStringLiteral("VR mirror window");
    QVector<VrProfile> fixedVrProfiles;
    for (VrProfile p : vr.profiles) {
        p.name = p.name.trimmed();
        p.id = p.id.trimmed();
        p.note = p.note.trimmed();
        p.application = p.application.trimmed();
        if (p.name.isEmpty() || p.id.isEmpty())
            continue;
        bool duplicate = false;
        for (const VrProfile &e : fixedVrProfiles)
            if (e.id == p.id || e.name.compare(p.name, Qt::CaseInsensitive) == 0)
                duplicate = true;
        if (duplicate)
            continue;
        p.builtin = false;
        fixVideo(p.video);
        if (p.captureMode != QStringLiteral("mirror") && p.captureMode != QStringLiteral("direct")
            && p.captureMode != QStringLiteral("stereo"))
            p.captureMode = QStringLiteral("mirror");
        fixedVrProfiles.append(p);
    }
    vr.profiles = fixedVrProfiles;
    if (vr.preferredRuntime.trimmed().isEmpty())
        vr.preferredRuntime = QStringLiteral("auto");
    if (vr.captureSourcePreference.trimmed().isEmpty())
        vr.captureSourcePreference = QStringLiteral("auto");

    // Unified profiles: keep valid data, drop duplicates and never keep a
    // credential in a profile.
    auto slug = [](const QString &name) {
        QString id = name.toLower();
        id.replace(QRegularExpression(QStringLiteral("[^a-z0-9]+")), QStringLiteral("-"));
        id.remove(QRegularExpression(QStringLiteral("^-+|-+$")));
        return id.isEmpty() ? QStringLiteral("profile") : id;
    };
    QVector<UnifiedProfile> fixedUnified;
    for (UnifiedProfile p : unifiedProfiles) {
        p.name = p.name.trimmed().left(80);
        p.note = p.note.trimmed().left(400);
        p.category = p.category.trimmed().left(60);
        if (p.name.isEmpty())
            continue;
        p.type = p.type.trimmed().toLower();
        if (p.type != QStringLiteral("recording") && p.type != QStringLiteral("streaming")
            && p.type != QStringLiteral("vr") && p.type != QStringLiteral("combined"))
            p.type = QStringLiteral("combined");
        p.id = p.id.trimmed().left(80);
        if (p.id.isEmpty())
            p.id = slug(p.name);
        bool duplicate = false;
        for (const UnifiedProfile &e : fixedUnified) {
            if (e.id == p.id || e.name.compare(p.name, Qt::CaseInsensitive) == 0)
                duplicate = true;
        }
        if (duplicate)
            continue;
        p.builtin = false;
        p.recordingsDir = p.recordingsDir.trimmed();
        if (p.container != QStringLiteral("mp4"))
            p.container = QStringLiteral("mkv");
        if (p.container == QStringLiteral("mp4"))
            p.remuxToMp4 = false;
        fixVideo(p.recordingVideo);
        fixVideo(p.streamingVideo);
        fixVideo(p.vrVideo);
        fixAudio(p.recordingAudio, true);
        fixAudio(p.streamingAudio, false);
        p.stream.streamKey.clear();
        p.stream.serverUrl.clear();
        for (StreamDestination &d : p.stream.destinations) {
            d.streamKey.clear();
            d.serverUrl.clear();
        }
        p.stream.reconnectMaxAttempts = std::clamp(p.stream.reconnectMaxAttempts, 0, 50);
        p.stream.reconnectInitialDelayMs = std::clamp(p.stream.reconnectInitialDelayMs, 250, 60000);
        p.stream.reconnectMaxDelayMs = std::clamp(p.stream.reconnectMaxDelayMs,
                                                  p.stream.reconnectInitialDelayMs, 300000);
        p.vrCaptureSource = p.vrCaptureSource.trimmed().toLower();
        if (p.vrCaptureSource != QStringLiteral("mirror") && p.vrCaptureSource != QStringLiteral("test")
            && p.vrCaptureSource != QStringLiteral("auto"))
            p.vrCaptureSource = QStringLiteral("auto");
        if (p.vrPreferredRuntime.trimmed().isEmpty())
            p.vrPreferredRuntime = QStringLiteral("auto");
        fixedUnified.append(p);
    }
    unifiedProfiles = fixedUnified;
    auto profileExists = [this](const QString &id) {
        static const QStringList builtinIds{"gaming-4k", "vr-gaming", "vr-streaming",
                                            "small-file", "streaming"};
        if (builtinIds.contains(id))
            return true;
        for (const UnifiedProfile &p : unifiedProfiles) {
            if (p.id == id)
                return true;
        }
        return false;
    };
    auto resolveProfileId = [this, &profileExists](const QString &raw) {
        const QString s = raw.trimmed();
        if (s.isEmpty())
            return QString();
        for (const UnifiedProfile &p : unifiedProfiles) {
            if (p.id == s || p.name.compare(s, Qt::CaseInsensitive) == 0)
                return p.id;
        }
        if (profileExists(s))
            return s;
        return QString();
    };
    activeProfileId = resolveProfileId(activeProfileId);
    defaultProfileId = resolveProfileId(defaultProfileId);
    QVector<GameProfileAssignment> fixedAssignments;
    for (GameProfileAssignment g : gameAssignments) {
        g.application = g.application.trimmed().left(100);
        g.pattern = g.pattern.trimmed().left(400);
        g.profileId = resolveProfileId(g.profileId);
        g.matchType = g.matchType.trimmed().toLower();
        static const QStringList matchTypes{"name", "process", "exe", "app_id", "regex"};
        if (!matchTypes.contains(g.matchType))
            g.matchType = QStringLiteral("name");
        if (g.pattern.isEmpty() || g.profileId.isEmpty())
            continue;
        if (g.matchType == QStringLiteral("regex")
            && !QRegularExpression(g.pattern).isValid())
            continue;
        if (g.application.isEmpty())
            g.application = g.pattern;
        g.id = g.id.trimmed().left(80);
        if (g.id.isEmpty())
            g.id = QStringLiteral("game-") + slug(g.application);
        bool duplicate = false;
        for (const GameProfileAssignment &e : fixedAssignments) {
            if (e.id == g.id)
                duplicate = true;
        }
        if (duplicate)
            g.id += QStringLiteral("-") + QString::number(fixedAssignments.size() + 1);
        fixedAssignments.append(g);
    }
    gameAssignments = fixedAssignments;
    optimization.cooldownSeconds = std::clamp(optimization.cooldownSeconds, 5, 600);
    while (benchmarkResults.size() > 30)
        benchmarkResults.removeFirst();

    overlay.dimOpacity = std::clamp(overlay.dimOpacity, 20, 100);
    overlay.overlayScale = std::clamp(overlay.overlayScale, 80, 125);
    overlay.monitorIndex = std::clamp(overlay.monitorIndex, -1, 32);
    overlay.monitorName = overlay.monitorName.trimmed();
    overlay.displayId = overlay.displayId.trimmed();
    overlay.displayConnector = overlay.displayConnector.trimmed();
    overlay.displayManufacturer = overlay.displayManufacturer.trimmed();
    overlay.displayModel = overlay.displayModel.trimmed();
    overlay.displaySerial = overlay.displaySerial.trimmed();
    auto fixShortcut = [](QString &seq, const QString &fallback) {
        seq = seq.trimmed();
        const QKeySequence parsed(seq, QKeySequence::PortableText);
        if (parsed.isEmpty())
            seq = fallback;
        else
            seq = parsed.toString(QKeySequence::PortableText);
    };
    fixShortcut(overlay.toggleOverlay, QStringLiteral("Meta+Shift+Z"));
    fixShortcut(overlay.toggleRecording, QStringLiteral("Meta+Shift+F9"));
    fixShortcut(overlay.toggleStreaming, QStringLiteral("Meta+Shift+F11"));
    fixShortcut(overlay.screenshot, QStringLiteral("Meta+Shift+F10"));
    overlay.toggleReplay = overlay.toggleReplay.trimmed();
    if (!overlay.toggleReplay.isEmpty())
        overlay.toggleReplay = QKeySequence(overlay.toggleReplay, QKeySequence::PortableText)
                                  .toString(QKeySequence::PortableText);
    // A new profile starts on the primary display. An empty ID is a legacy
    // value and is resolved against the connected screens on the next start.
    if (overlay.displayId.isEmpty() && overlay.displayConnector.isEmpty()
        && overlay.monitorName.isEmpty() && overlay.monitorIndex < 0)
        overlay.displayId = QStringLiteral("primary");
    return;
}

bool AppSettings::isValid() const
{
    return !recordingsDir.isEmpty() && recordingVideo.width > 0 && recordingVideo.height > 0
           && recordingVideo.fps > 0 && recordingAudio.trackCount >= 1
           && recordingAudio.trackCount <= 4;
}

AppSettings AppSettings::defaults()
{
    AppSettings s;
    s.recordingsDir = defaultRecordingsDir();
    s.screenshotsDir = defaultScreenshotsDir();
    s.recordingVideo = VideoSettings{};
    s.recordingAudio = AudioProfile{};
    s.streamingVideo = streamDefaults();
    s.streamingAudio = streamingAudioDefaults();
    s.stream.provider = StreamProvider::YouTube;
    ensureStreamDestinations(s.stream);
    syncStreamFromActive(s.stream);

    VrSettings &vr = s.vr;
    const QVector<VrProfile> vrProfiles = builtInVrProfiles();
    const VrProfile *defaultVr = findVrProfile({}, QStringLiteral("vr-1440p60-hevc"));
    if (defaultVr) {
        vr.video = defaultVr->video;
        vr.profileName = defaultVr->name;
        vr.activeProfileId = defaultVr->id;
    }
    Q_UNUSED(vrProfiles);
    vr.mirror.kind = CaptureKind::VrMirror;
    vr.mirror.label = QStringLiteral("VR mirror (WiVRn)");
    return s;
}

QJsonObject AppSettings::toJson() const
{
    QJsonObject o;
    o["version"] = version;
    o["recordings_dir"] = recordingsDir;
    o["screenshots_dir"] = screenshotsDir;
    o["container"] = container;
    o["remux_to_mp4"] = remuxToMp4;
    o["filename_template"] = filenameTemplate;
    o["date_format"] = dateFormat;
    o["time_format"] = timeFormat;
    o["low_space_warning_gb"] = lowSpaceWarningGb;
    o["auto_cleanup"] = autoCleanup;
    o["cleanup_keep_days"] = cleanupKeepDays;
    QJsonArray presets;
    for (const VideoPreset &p : customPresets)
        presets.append(presetToJson(p));
    o["custom_presets"] = presets;
    QJsonArray streamPresetsJson;
    for (const VideoPreset &p : customStreamPresets)
        streamPresetsJson.append(presetToJson(p));
    o["custom_stream_presets"] = streamPresetsJson;
    o["keyframe_when_streaming"] = keyframeWhenStreaming;
    o["show_tray_icon"] = showTrayIcon;
    o["limit_preview_fps"] = limitPreviewFps;
    o["recording_source"] = sourceToJson(recordingSource);
    o["recording_video"] = videoToJson(recordingVideo);
    o["recording_audio"] = audioToJson(recordingAudio);
    o["streaming_video"] = videoToJson(streamingVideo);
    o["streaming_audio"] = audioToJson(streamingAudio);

    QJsonObject st;
    st["provider"] = int(stream.provider);
    st["server_url"] = stream.serverUrl;
    st["stream_key"] = stream.streamKey;
    st["preview"] = stream.previewEnabled;
    st["auto_reconnect"] = stream.autoReconnect;
    st["active_destination_id"] = stream.activeDestinationId;
    st["reconnect_max_attempts"] = stream.reconnectMaxAttempts;
    st["reconnect_initial_delay_ms"] = stream.reconnectInitialDelayMs;
    st["reconnect_max_delay_ms"] = stream.reconnectMaxDelayMs;
    st["auto_bitrate_min_kbps"] = stream.autoBitrateMinKbps;
    st["auto_bitrate_max_kbps"] = stream.autoBitrateMaxKbps;
    QJsonArray dests;
    for (const StreamDestination &d : stream.destinations) {
        QJsonObject o2;
        o2["id"] = d.id;
        o2["name"] = d.name;
        o2["provider"] = int(d.provider);
        o2["server_url"] = d.serverUrl;
        o2["stream_key"] = d.streamKey;
        o2["supports_hevc"] = d.supportsHevc;
        dests.append(o2);
    }
    st["destinations"] = dests;
    o["stream"] = st;

    QJsonObject vr;
    vr["enabled"] = this->vr.enabled;
    vr["auto_switch"] = this->vr.autoSwitch;
    vr["profile_name"] = this->vr.profileName;
    vr["preferred_runtime"] = this->vr.preferredRuntime;
    vr["capture_source_preference"] = this->vr.captureSourcePreference;
    vr["mirror"] = sourceToJson(this->vr.mirror);
    vr["video"] = videoToJson(this->vr.video);
    vr["record_mirror_while_streaming"] = this->vr.recordMirrorWhileStreaming;
    vr["preferred_process"] = this->vr.preferredProcess;
    QJsonArray vrProfiles;
    for (const VrProfile &p : this->vr.profiles) {
        QJsonObject q;
        q["id"] = p.id;
        q["name"] = p.name;
        q["note"] = p.note;
        q["application"] = p.application;
        q["video"] = videoToJson(p.video);
        q["source"] = sourceToJson(p.source);
        q["has_source"] = p.hasSource;
        q["capture_mode"] = p.captureMode;
        vrProfiles.append(q);
    }
    vr["capture_mode"] = this->vr.captureMode;
    vr["active_profile_id"] = this->vr.activeProfileId;
    vr["profiles"] = vrProfiles;
    vr["source_configured"] = this->vr.sourceConfigured;
    vr["stop_on_session_end"] = this->vr.stopOnSessionEnd;
    vr["auto_recover_capture"] = this->vr.autoRecoverCapture;
    vr["window_id"] = this->vr.windowId;
    vr["window_class"] = this->vr.windowClass;
    vr["window_pid"] = this->vr.windowPid;
    vr["source_width"] = this->vr.sourceWidth;
    vr["source_height"] = this->vr.sourceHeight;
    vr["game_audio_recording"] = this->vr.gameAudioRecording;
    vr["game_audio_streaming"] = this->vr.gameAudioStreaming;
    vr["headset_mic_recording"] = this->vr.headsetMicRecording;
    vr["headset_mic_streaming"] = this->vr.headsetMicStreaming;
    vr["virtual_speaker_recording"] = this->vr.virtualSpeakerRecording;
    vr["virtual_speaker_streaming"] = this->vr.virtualSpeakerStreaming;
    o["vr"] = vr;

    QJsonObject ov;
    ov["enabled"] = overlay.enabled;
    ov["toggle_overlay"] = overlay.toggleOverlay;
    ov["toggle_recording"] = overlay.toggleRecording;
    ov["toggle_streaming"] = overlay.toggleStreaming;
    ov["screenshot"] = overlay.screenshot;
    ov["toggle_replay"] = overlay.toggleReplay;
    ov["monitor_index"] = overlay.monitorIndex;
    ov["monitor_name"] = overlay.monitorName;
    ov["remember_monitor"] = overlay.rememberMonitor;
    ov["display_id"] = overlay.displayId;
    ov["display_connector"] = overlay.displayConnector;
    ov["display_manufacturer"] = overlay.displayManufacturer;
    ov["display_model"] = overlay.displayModel;
    ov["display_serial"] = overlay.displaySerial;
    ov["hide_from_capture"] = overlay.hideFromCapture;
    ov["dim_opacity"] = overlay.dimOpacity;
    ov["show_on_all_monitors"] = overlay.showOnAllMonitors;
    ov["show_replay"] = overlay.showReplay;
    ov["show_recording"] = overlay.showRecording;
    ov["show_streaming"] = overlay.showStreaming;
    ov["show_vr"] = overlay.showVr;
    ov["show_performance"] = overlay.showPerformance;
    ov["show_quick_actions"] = overlay.showQuickActions;
    ov["show_profile_selector"] = overlay.showProfileSelector;
    ov["show_screenshot"] = overlay.showScreenshot;
    ov["overlay_scale"] = overlay.overlayScale;
    o["overlay"] = ov;

    o["active_profile_id"] = activeProfileId;
    o["default_profile_id"] = defaultProfileId;
    o["auto_profile_switching"] = autoProfileSwitching;
    o["legacy_profiles_migrated"] = legacyProfilesMigrated;
    QJsonArray unified;
    for (const UnifiedProfile &p : unifiedProfiles)
        unified.append(unifiedProfileToJson(p));
    o["unified_profiles"] = unified;
    QJsonArray assignments;
    for (const GameProfileAssignment &g : gameAssignments) {
        assignments.append(QJsonObject{
            {"id", g.id}, {"application", g.application}, {"match_type", g.matchType},
            {"pattern", g.pattern}, {"profile_id", g.profileId}, {"enabled", g.enabled},
            {"priority", g.priority}, {"auto_start_recording", g.autoStartRecording},
            {"auto_start_streaming", g.autoStartStreaming}});
    }
    o["game_assignments"] = assignments;
    o["optimization"] = QJsonObject{
        {"automatic", optimization.automatic},
        {"allow_bitrate_reduction", optimization.allowBitrateReduction},
        {"allow_fps_reduction", optimization.allowFpsReduction},
        {"allow_resolution_reduction", optimization.allowResolutionReduction},
        {"cooldown_seconds", optimization.cooldownSeconds}};
    QJsonArray benchmarks;
    for (const BenchmarkResult &b : benchmarkResults) {
        benchmarks.append(QJsonObject{
            {"id", b.id}, {"kind", b.kind}, {"label", b.label}, {"timestamp", b.timestamp},
            {"config_summary", b.configSummary}, {"encoder", b.encoder},
            {"duration_seconds", b.durationSeconds}, {"average_fps", b.averageFps},
            {"minimum_fps", b.minimumFps}, {"recording_kbps", b.recordingKbps},
            {"cpu_percent", b.cpuPercent}, {"gpu_percent", b.gpuPercent},
            {"gpu_encoder_percent", b.gpuEncoderPercent},
            {"gpu_memory_used_mb", b.gpuMemoryUsedMb}, {"dropped_frames", b.droppedFrames},
            {"encoder_lag_frames", b.encoderLagFrames}, {"file_size_bytes", double(b.fileSizeBytes)},
            {"width", b.width}, {"height", b.height}, {"fps", b.fps}, {"codec", b.codec},
            {"errors", QJsonArray::fromStringList(b.errors)}});
    }
    o["benchmark_results"] = benchmarks;
    return o;
}

AppSettings AppSettings::fromJson(const QJsonObject &o)
{
    AppSettings d = defaults();
    if (o.isEmpty())
        return d;
    AppSettings s;
    s.version = o.value("version").toInt(1);
    s.recordingsDir = o.value("recordings_dir").toString(d.recordingsDir);
    s.screenshotsDir = o.value("screenshots_dir").toString(d.screenshotsDir);
    s.container = o.value("container").toString(d.container);
    s.remuxToMp4 = o.value("remux_to_mp4").toBool(d.remuxToMp4);
    s.filenameTemplate = o.value("filename_template").toString(d.filenameTemplate);
    s.dateFormat = o.value("date_format").toString(d.dateFormat);
    s.timeFormat = o.value("time_format").toString(d.timeFormat);
    s.lowSpaceWarningGb = o.value("low_space_warning_gb").toInt(d.lowSpaceWarningGb);
    s.autoCleanup = o.value("auto_cleanup").toBool(d.autoCleanup);
    s.cleanupKeepDays = o.value("cleanup_keep_days").toInt(d.cleanupKeepDays);
    for (const QJsonValue &v : o.value("custom_presets").toArray())
        s.customPresets.append(presetFromJson(v.toObject()));
    for (const QJsonValue &v : o.value("custom_stream_presets").toArray())
        s.customStreamPresets.append(presetFromJson(v.toObject()));
    s.keyframeWhenStreaming = o.value("keyframe_when_streaming").toBool(d.keyframeWhenStreaming);
    s.showTrayIcon = o.value("show_tray_icon").toBool(d.showTrayIcon);
    s.limitPreviewFps = o.value("limit_preview_fps").toBool(d.limitPreviewFps);
    s.recordingSource = sourceFromJson(o.value("recording_source").toObject(), d.recordingSource);
    s.recordingVideo = videoFromJson(o.value("recording_video").toObject(), d.recordingVideo);
    s.recordingAudio = audioFromJson(o.value("recording_audio").toObject(), d.recordingAudio);
    s.streamingVideo = videoFromJson(o.value("streaming_video").toObject(), d.streamingVideo);
    s.streamingAudio = audioFromJson(o.value("streaming_audio").toObject(), d.streamingAudio);

    const QJsonObject st = o.value("stream").toObject();
    s.stream.provider = StreamProvider(std::clamp(st.value("provider").toInt(int(d.stream.provider)), 0, 2));
    s.stream.serverUrl = st.value("server_url").toString();
    s.stream.streamKey = st.value("stream_key").toString();
    s.stream.previewEnabled = st.value("preview").toBool(d.stream.previewEnabled);
    s.stream.autoReconnect = st.value("auto_reconnect").toBool(d.stream.autoReconnect);
    s.stream.activeDestinationId = st.value("active_destination_id").toString();
    s.stream.reconnectMaxAttempts = st.value("reconnect_max_attempts").toInt(d.stream.reconnectMaxAttempts);
    s.stream.reconnectInitialDelayMs = st.value("reconnect_initial_delay_ms").toInt(d.stream.reconnectInitialDelayMs);
    s.stream.reconnectMaxDelayMs = st.value("reconnect_max_delay_ms").toInt(d.stream.reconnectMaxDelayMs);
    s.stream.autoBitrateMinKbps = st.value("auto_bitrate_min_kbps").toInt(d.stream.autoBitrateMinKbps);
    s.stream.autoBitrateMaxKbps = st.value("auto_bitrate_max_kbps").toInt(d.stream.autoBitrateMaxKbps);
    for (const QJsonValue &v : st.value("destinations").toArray()) {
        const QJsonObject o2 = v.toObject();
        StreamDestination dst;
        dst.id = o2.value("id").toString();
        dst.name = o2.value("name").toString();
        dst.provider = StreamProvider(std::clamp(o2.value("provider").toInt(0), 0, 2));
        dst.serverUrl = o2.value("server_url").toString();
        dst.streamKey = o2.value("stream_key").toString();
        dst.supportsHevc = o2.value("supports_hevc").toBool(false);
        if (!dst.id.trimmed().isEmpty() || !dst.name.trimmed().isEmpty())
            s.stream.destinations.append(dst);
    }
    if (st.contains(QStringLiteral("destinations"))) {
        // Older files without the array are migrated by sanitize(). A file with
        // an empty array keeps the legacy fields and gets default destinations.
        s.stream.activeDestinationId = st.value("active_destination_id").toString();
    } else {
        // No destinations array: leave it empty so sanitize() migrates the
        // single legacy destination without duplicating it.
        s.stream.destinations.clear();
    }

    const QJsonObject vr = o.value("vr").toObject();
    s.vr.enabled = vr.value("enabled").toBool(d.vr.enabled);
    s.vr.autoSwitch = vr.value("auto_switch").toBool(d.vr.autoSwitch);
    s.vr.profileName = vr.value("profile_name").toString(d.vr.profileName);
    s.vr.mirror = sourceFromJson(vr.value("mirror").toObject(), d.vr.mirror);
    s.vr.video = videoFromJson(vr.value("video").toObject(), d.vr.video);
    s.vr.recordMirrorWhileStreaming = vr.value("record_mirror_while_streaming").toBool(d.vr.recordMirrorWhileStreaming);
    s.vr.preferredProcess = vr.value("preferred_process").toString(d.vr.preferredProcess);
    s.vr.captureMode = vr.value("capture_mode").toString(d.vr.captureMode);
    s.vr.activeProfileId = vr.value("active_profile_id").toString(d.vr.activeProfileId);
    s.vr.sourceConfigured = vr.value("source_configured").toBool(d.vr.sourceConfigured);
    s.vr.stopOnSessionEnd = vr.value("stop_on_session_end").toBool(d.vr.stopOnSessionEnd);
    s.vr.autoRecoverCapture = vr.value("auto_recover_capture").toBool(d.vr.autoRecoverCapture);
    s.vr.windowId = vr.value("window_id").toString(d.vr.windowId);
    s.vr.windowClass = vr.value("window_class").toString(d.vr.windowClass);
    s.vr.windowPid = vr.value("window_pid").toInt(d.vr.windowPid);
    s.vr.sourceWidth = vr.value("source_width").toInt(d.vr.sourceWidth);
    s.vr.sourceHeight = vr.value("source_height").toInt(d.vr.sourceHeight);
    s.vr.gameAudioRecording = vr.value("game_audio_recording").toBool(d.vr.gameAudioRecording);
    s.vr.gameAudioStreaming = vr.value("game_audio_streaming").toBool(d.vr.gameAudioStreaming);
    s.vr.headsetMicRecording = vr.value("headset_mic_recording").toBool(d.vr.headsetMicRecording);
    s.vr.headsetMicStreaming = vr.value("headset_mic_streaming").toBool(d.vr.headsetMicStreaming);
    s.vr.virtualSpeakerRecording = vr.value("virtual_speaker_recording").toBool(d.vr.virtualSpeakerRecording);
    s.vr.virtualSpeakerStreaming = vr.value("virtual_speaker_streaming").toBool(d.vr.virtualSpeakerStreaming);
    s.vr.preferredRuntime = vr.value("preferred_runtime").toString(d.vr.preferredRuntime);
    s.vr.captureSourcePreference = vr.value("capture_source_preference").toString(d.vr.captureSourcePreference);
    s.vr.profiles.clear();
    for (const QJsonValue &v : vr.value("profiles").toArray()) {
        const QJsonObject q = v.toObject();
        VrProfile p;
        p.id = q.value("id").toString();
        p.name = q.value("name").toString();
        p.note = q.value("note").toString();
        p.application = q.value("application").toString();
        p.video = videoFromJson(q.value("video").toObject(), d.vr.video);
        p.source = sourceFromJson(q.value("source").toObject(), d.vr.mirror);
        p.hasSource = q.value("has_source").toBool(false);
        p.captureMode = q.value("capture_mode").toString(QStringLiteral("mirror"));
        p.builtin = false;
        if (!p.name.trimmed().isEmpty())
            s.vr.profiles.append(p);
    }

    const QJsonObject ov = o.value("overlay").toObject();
    s.overlay.enabled = ov.value("enabled").toBool(d.overlay.enabled);
    s.overlay.toggleOverlay = ov.value("toggle_overlay").toString(d.overlay.toggleOverlay);
    s.overlay.toggleRecording = ov.value("toggle_recording").toString(d.overlay.toggleRecording);
    s.overlay.toggleStreaming = ov.value("toggle_streaming").toString(d.overlay.toggleStreaming);
    s.overlay.screenshot = ov.value("screenshot").toString(d.overlay.screenshot);
    s.overlay.toggleReplay = ov.value("toggle_replay").toString(d.overlay.toggleReplay);
    s.overlay.monitorIndex = ov.value("monitor_index").toInt(d.overlay.monitorIndex);
    s.overlay.monitorName = ov.value("monitor_name").toString(d.overlay.monitorName);
    s.overlay.rememberMonitor = ov.value("remember_monitor").toBool(d.overlay.rememberMonitor);
    s.overlay.displayId = ov.value("display_id").toString(d.overlay.displayId);
    s.overlay.displayConnector = ov.value("display_connector").toString();
    s.overlay.displayManufacturer = ov.value("display_manufacturer").toString();
    s.overlay.displayModel = ov.value("display_model").toString();
    s.overlay.displaySerial = ov.value("display_serial").toString();
    if (!ov.contains(QStringLiteral("display_id"))) {
        // A file from the older build. Keep the connector so the first display
        // lookup can resolve it without losing the user's monitor choice.
        s.overlay.displayId.clear();
        s.overlay.displayConnector = s.overlay.monitorName.trimmed();
    }
    s.overlay.hideFromCapture = ov.value("hide_from_capture").toBool(d.overlay.hideFromCapture);
    s.overlay.dimOpacity = ov.value("dim_opacity").toInt(d.overlay.dimOpacity);
    s.overlay.showOnAllMonitors = ov.value("show_on_all_monitors").toBool(d.overlay.showOnAllMonitors);
    s.overlay.showReplay = ov.value("show_replay").toBool(d.overlay.showReplay);
    s.overlay.showRecording = ov.value("show_recording").toBool(d.overlay.showRecording);
    s.overlay.showStreaming = ov.value("show_streaming").toBool(d.overlay.showStreaming);
    s.overlay.showVr = ov.value("show_vr").toBool(d.overlay.showVr);
    s.overlay.showPerformance = ov.value("show_performance").toBool(d.overlay.showPerformance);
    s.overlay.showQuickActions = ov.value("show_quick_actions").toBool(d.overlay.showQuickActions);
    s.overlay.showProfileSelector = ov.value("show_profile_selector").toBool(d.overlay.showProfileSelector);
    s.overlay.showScreenshot = ov.value("show_screenshot").toBool(d.overlay.showScreenshot);
    s.overlay.overlayScale = ov.value("overlay_scale").toInt(d.overlay.overlayScale);

    s.activeProfileId = o.value("active_profile_id").toString();
    s.defaultProfileId = o.value("default_profile_id").toString();
    s.autoProfileSwitching = o.value("auto_profile_switching").toBool(d.autoProfileSwitching);
    s.legacyProfilesMigrated = o.value("legacy_profiles_migrated").toBool(d.legacyProfilesMigrated);
    for (const QJsonValue &v : o.value("unified_profiles").toArray()) {
        UnifiedProfile p;
        if (unifiedProfileFromJson(v.toObject(), &p))
            s.unifiedProfiles.append(p);
    }
    for (const QJsonValue &v : o.value("game_assignments").toArray()) {
        const QJsonObject g = v.toObject();
        GameProfileAssignment a;
        a.id = g.value("id").toString();
        a.application = g.value("application").toString();
        a.matchType = g.value("match_type").toString(QStringLiteral("name"));
        a.pattern = g.value("pattern").toString();
        a.profileId = g.value("profile_id").toString();
        a.enabled = g.value("enabled").toBool(true);
        a.priority = g.value("priority").toInt(0);
        a.autoStartRecording = g.value("auto_start_recording").toBool(false);
        a.autoStartStreaming = g.value("auto_start_streaming").toBool(false);
        s.gameAssignments.append(a);
    }
    const QJsonObject opt = o.value("optimization").toObject();
    s.optimization.automatic = opt.value("automatic").toBool(d.optimization.automatic);
    s.optimization.allowBitrateReduction = opt.value("allow_bitrate_reduction").toBool(d.optimization.allowBitrateReduction);
    s.optimization.allowFpsReduction = opt.value("allow_fps_reduction").toBool(d.optimization.allowFpsReduction);
    s.optimization.allowResolutionReduction = opt.value("allow_resolution_reduction").toBool(d.optimization.allowResolutionReduction);
    s.optimization.cooldownSeconds = opt.value("cooldown_seconds").toInt(d.optimization.cooldownSeconds);
    for (const QJsonValue &v : o.value("benchmark_results").toArray()) {
        const QJsonObject b = v.toObject();
        BenchmarkResult r;
        r.id = b.value("id").toString();
        if (r.id.isEmpty())
            continue;
        r.kind = b.value("kind").toString();
        r.label = b.value("label").toString();
        r.timestamp = b.value("timestamp").toString();
        r.configSummary = b.value("config_summary").toString();
        r.encoder = b.value("encoder").toString();
        r.durationSeconds = b.value("duration_seconds").toDouble();
        r.averageFps = b.value("average_fps").toDouble();
        r.minimumFps = b.value("minimum_fps").toDouble();
        r.recordingKbps = b.value("recording_kbps").toDouble();
        r.cpuPercent = b.value("cpu_percent").toDouble(-1.0);
        r.gpuPercent = b.value("gpu_percent").toDouble(-1.0);
        r.gpuEncoderPercent = b.value("gpu_encoder_percent").toDouble(-1.0);
        r.gpuMemoryUsedMb = b.value("gpu_memory_used_mb").toInt();
        r.droppedFrames = b.value("dropped_frames").toInt();
        r.encoderLagFrames = b.value("encoder_lag_frames").toInt();
        r.fileSizeBytes = qint64(b.value("file_size_bytes").toDouble());
        r.width = b.value("width").toInt();
        r.height = b.value("height").toInt();
        r.fps = b.value("fps").toInt();
        r.codec = b.value("codec").toString();
        for (const QJsonValue &e : b.value("errors").toArray())
            r.errors << e.toString();
        s.benchmarkResults.append(r);
    }
    s.sanitize();
    return s;
}

QJsonObject unifiedProfileToJson(const UnifiedProfile &p)
{
    QJsonObject o;
    o["id"] = p.id;
    o["name"] = p.name;
    o["note"] = p.note;
    o["category"] = p.category;
    o["type"] = p.type;
    o["builtin"] = p.builtin;
    o["created_at"] = p.createdAt.isValid() ? p.createdAt.toString(Qt::ISODate) : QString();
    o["last_used_at"] = p.lastUsedAt.isValid() ? p.lastUsedAt.toString(Qt::ISODate) : QString();
    o["has_recording"] = p.hasRecording;
    o["has_streaming"] = p.hasStreaming;
    o["has_vr"] = p.hasVr;
    o["recording"] = QJsonObject{
        {"recordings_dir", p.recordingsDir}, {"container", p.container},
        {"remux_to_mp4", p.remuxToMp4}, {"video", videoToJson(p.recordingVideo)},
        {"audio", audioToJson(p.recordingAudio)}};
    o["streaming"] = QJsonObject{
        {"video", videoToJson(p.streamingVideo)}, {"audio", audioToJson(p.streamingAudio)},
        {"stream", profileStreamToJson(p.stream)}};
    o["vr"] = QJsonObject{
        {"enabled", p.vrEnabled}, {"preferred_runtime", p.vrPreferredRuntime},
        {"capture_source", p.vrCaptureSource}, {"mirror_source", p.vrMirrorSource},
        {"record_mirror_while_streaming", p.vrRecordMirrorWhileStreaming},
        {"video", videoToJson(p.vrVideo)},
        {"game_audio_recording", p.vrGameAudioRecording},
        {"game_audio_streaming", p.vrGameAudioStreaming},
        {"headset_mic_recording", p.vrHeadsetMicRecording},
        {"headset_mic_streaming", p.vrHeadsetMicStreaming},
        {"virtual_speaker_recording", p.vrVirtualSpeakerRecording},
        {"virtual_speaker_streaming", p.vrVirtualSpeakerStreaming}};
    return o;
}

bool isSafeProfileRecordingsDir(const QString &dir)
{
    const QString raw = dir.trimmed();
    if (raw.isEmpty())
        return true;
    if (!QDir::isAbsolutePath(raw) || raw.contains(QStringLiteral("..")))
        return false;
    const QString cleaned = QDir::cleanPath(raw);
    if (cleaned == QStringLiteral("/") || cleaned == QStringLiteral("/home")
        || cleaned == QStringLiteral("/root"))
        return false;
    auto under = [&cleaned](const QString &root) {
        if (cleaned == root)
            return false;
        const QString prefix = root.endsWith(QLatin1Char('/')) ? root : root + QLatin1Char('/');
        return cleaned.startsWith(prefix) && cleaned.size() > prefix.size();
    };
    const QString home = QDir::cleanPath(QDir::homePath());
    if (!home.isEmpty() && home != QStringLiteral("/") && under(home))
        return true;
    // Media/removable mounts and temporary folders are common recording targets.
    // System paths (/etc, /usr, /var/lib, /boot, /proc, ...) and other users'
    // homes are not in this allowlist.
    if (under(QStringLiteral("/run/media")) || under(QStringLiteral("/media"))
        || under(QStringLiteral("/mnt")) || under(QStringLiteral("/tmp"))
        || under(QStringLiteral("/var/tmp")))
        return true;
    return false;
}

bool unifiedProfileFromJson(const QJsonObject &input, UnifiedProfile *out, QString *error)
{
    auto bad = [error](const QString &m) {
        if (error)
            *error = m;
        return false;
    };
    QJsonObject o = input;
    if (o.contains(QStringLiteral("profile")) && o.value(QStringLiteral("profile")).isObject())
        o = o.value(QStringLiteral("profile")).toObject();
    UnifiedProfile p;
    p.id = o.value(QStringLiteral("id")).toString().trimmed();
    p.name = o.value(QStringLiteral("name")).toString().trimmed();
    if (p.name.isEmpty())
        return bad(QStringLiteral("A profile name is required."));
    p.note = o.value(QStringLiteral("note")).toString().trimmed();
    p.category = o.value(QStringLiteral("category")).toString().trimmed();
    p.type = o.value(QStringLiteral("type")).toString(QStringLiteral("combined")).trimmed().toLower();
    static const QStringList types{"recording", "streaming", "vr", "combined"};
    if (!types.contains(p.type))
        return bad(QStringLiteral("Profile type must be recording, streaming, vr or combined."));
    p.builtin = false;
    const QDateTime created = QDateTime::fromString(o.value(QStringLiteral("created_at")).toString(), Qt::ISODate);
    const QDateTime used = QDateTime::fromString(o.value(QStringLiteral("last_used_at")).toString(), Qt::ISODate);
    p.createdAt = created.isValid() ? created : QDateTime::currentDateTimeUtc();
    p.lastUsedAt = used;

    auto validVideo = [](const VideoSettings &v) {
        return v.width >= 320 && v.height >= 240 && v.width <= 7680 && v.height <= 4320
               && !(v.width & 1) && !(v.height & 1) && v.fps >= 1 && v.fps <= 240
               && v.keyframeSeconds >= 1 && v.keyframeSeconds <= 10
               && v.bitrateKbps >= 0 && v.bitrateKbps <= 100000
               && (v.maxFileSizeMb == 0 || v.maxFileSizeMb >= 512);
    };
    static const QStringList scaling{"nearest", "bilinear", "bicubic", "lanczos"};
    p.hasRecording = o.value(QStringLiteral("has_recording")).toBool(false)
                     || p.type == QStringLiteral("recording") || p.type == QStringLiteral("combined");
    // VR profiles also carry the recording video/audio settings used when
    // the mirror is recorded, even though their primary type is VR.
    if (p.hasRecording || (p.type == QStringLiteral("vr") && o.value(QStringLiteral("recording")).isObject())) {
        const QJsonObject r = o.value(QStringLiteral("recording")).toObject();
        p.recordingsDir = r.value(QStringLiteral("recordings_dir")).toString().trimmed();
        if (!isSafeProfileRecordingsDir(p.recordingsDir))
            return bad(QStringLiteral("The profile has an unsafe recordings folder."));
        p.container = r.value(QStringLiteral("container")).toString(QStringLiteral("mkv")).toLower();
        if (p.container != QStringLiteral("mkv") && p.container != QStringLiteral("mp4"))
            return bad(QStringLiteral("Recording container must be mkv or mp4."));
        p.remuxToMp4 = r.value(QStringLiteral("remux_to_mp4")).toBool(false);
        p.recordingVideo = videoFromJson(r.value(QStringLiteral("video")).toObject());
        if (!validVideo(p.recordingVideo) || !scaling.contains(p.recordingVideo.scaling.toLower()))
            return bad(QStringLiteral("The profile has invalid recording video settings."));
        p.recordingAudio = audioFromJson(r.value(QStringLiteral("audio")).toObject());
        if (p.recordingAudio.trackCount < 1 || p.recordingAudio.trackCount > 4)
            return bad(QStringLiteral("Recording audio track count must be 1 to 4."));
        QString audioError;
        if (!validateAudioQuality(p.recordingAudio, true, &audioError))
            return bad(audioError);
    }
    p.hasStreaming = o.value(QStringLiteral("has_streaming")).toBool(false)
                     || p.type == QStringLiteral("streaming") || p.type == QStringLiteral("combined");
    if (p.hasStreaming) {
        const QJsonObject s = o.value(QStringLiteral("streaming")).toObject();
        p.streamingVideo = videoFromJson(s.value(QStringLiteral("video")).toObject());
        if (!validVideo(p.streamingVideo) || !scaling.contains(p.streamingVideo.scaling.toLower()))
            return bad(QStringLiteral("The profile has invalid streaming video settings."));
        p.streamingAudio = audioFromJson(s.value(QStringLiteral("audio")).toObject());
        QString audioError;
        if (!validateAudioQuality(p.streamingAudio, false, &audioError))
            return bad(audioError);
        p.stream = profileStreamFromJson(s.value(QStringLiteral("stream")).toObject());
        const QString url = p.stream.serverUrl.trimmed();
        if (!url.isEmpty() && !url.startsWith(QStringLiteral("rtmp://"), Qt::CaseInsensitive)
            && !url.startsWith(QStringLiteral("rtmps://"), Qt::CaseInsensitive))
            return bad(QStringLiteral("Streaming server URL must use rtmp:// or rtmps://."));
        for (const StreamDestination &d : p.stream.destinations) {
            const QString du = d.serverUrl.trimmed();
            if (!du.isEmpty() && !du.startsWith(QStringLiteral("rtmp://"), Qt::CaseInsensitive)
                && !du.startsWith(QStringLiteral("rtmps://"), Qt::CaseInsensitive))
                return bad(QStringLiteral("A profile destination URL must use rtmp:// or rtmps://."));
        }
    }
    const QJsonObject vrBlock = o.value(QStringLiteral("vr")).toObject();
    // Combined profiles are recording + streaming + audio. They include VR only
    // when a vr block is present (or has_vr is explicitly set); a combined
    // profile without a vr block must not silently enable or overwrite VR.
    p.hasVr = o.value(QStringLiteral("has_vr")).toBool(false) || p.type == QStringLiteral("vr")
              || (p.type == QStringLiteral("combined") && o.value(QStringLiteral("vr")).isObject());
    if (p.hasVr) {
        const QJsonObject &v = vrBlock;
        p.vrEnabled = v.value(QStringLiteral("enabled")).toBool(p.type == QStringLiteral("vr"));
        p.vrPreferredRuntime = v.value(QStringLiteral("preferred_runtime")).toString(QStringLiteral("auto"));
        p.vrCaptureSource = v.value(QStringLiteral("capture_source")).toString(QStringLiteral("auto")).toLower();
        if (p.vrCaptureSource != QStringLiteral("auto") && p.vrCaptureSource != QStringLiteral("mirror")
            && p.vrCaptureSource != QStringLiteral("test"))
            return bad(QStringLiteral("VR capture source preference must be auto, mirror or test."));
        p.vrMirrorSource = v.value(QStringLiteral("mirror_source")).toString();
        p.vrRecordMirrorWhileStreaming = v.value(QStringLiteral("record_mirror_while_streaming")).toBool(true);
        p.vrVideo = videoFromJson(v.value(QStringLiteral("video")).toObject());
        if (!validVideo(p.vrVideo) || !scaling.contains(p.vrVideo.scaling.toLower()))
            return bad(QStringLiteral("The profile has invalid VR video settings."));
        p.vrGameAudioRecording = v.value(QStringLiteral("game_audio_recording")).toBool(true);
        p.vrGameAudioStreaming = v.value(QStringLiteral("game_audio_streaming")).toBool(true);
        p.vrHeadsetMicRecording = v.value(QStringLiteral("headset_mic_recording")).toBool(false);
        p.vrHeadsetMicStreaming = v.value(QStringLiteral("headset_mic_streaming")).toBool(false);
        p.vrVirtualSpeakerRecording = v.value(QStringLiteral("virtual_speaker_recording")).toBool(true);
        p.vrVirtualSpeakerStreaming = v.value(QStringLiteral("virtual_speaker_streaming")).toBool(true);
    }
    if (out)
        *out = p;
    return true;
}

const UnifiedProfile *findUnifiedProfile(const QVector<UnifiedProfile> &custom, const QString &idOrName)
{
    for (const UnifiedProfile &p : custom) {
        if (p.id.compare(idOrName, Qt::CaseInsensitive) == 0
            || p.name.compare(idOrName, Qt::CaseInsensitive) == 0)
            return &p;
    }
    return nullptr;
}

const QStringList &profileTypes()
{
    static const QStringList types{QStringLiteral("combined"), QStringLiteral("recording"),
                                   QStringLiteral("streaming"), QStringLiteral("vr")};
    return types;
}

QString profileTypeLabel(const QString &type)
{
    if (type == QStringLiteral("recording")) return QStringLiteral("Recording");
    if (type == QStringLiteral("streaming")) return QStringLiteral("Streaming");
    if (type == QStringLiteral("vr")) return QStringLiteral("VR");
    return QStringLiteral("Combined");
}

SettingsStore::SettingsStore(QString path)
    : m_path(path.isEmpty() ? configFilePath() : std::move(path))
{
    m_settings = AppSettings::defaults();
}

bool SettingsStore::load(QString *error)
{
    QFile f(m_path);
    if (!f.exists()) {
        m_settings = AppSettings::defaults();
        return true;
    }
    if (!f.open(QIODevice::ReadOnly)) {
        if (error)
            *error = QStringLiteral("Cannot open %1: %2").arg(m_path, f.errorString());
        return false;
    }
    const QByteArray data = f.readAll();
    f.close();
    auto backupInvalid = [this](const QString &why) {
        const QString backup = m_path + QStringLiteral(".invalid");
        QFile::remove(backup);
        const bool copied = QFile::copy(m_path, backup);
        m_lastWarning = copied
                            ? QStringLiteral("Invalid settings JSON (%1). A backup was saved to %2 and safe defaults were loaded.")
                                  .arg(why, backup)
                            : QStringLiteral("Invalid settings JSON (%1). Safe defaults were loaded.").arg(why);
        return m_lastWarning;
    };
    QJsonParseError parseError{};
    const QJsonDocument doc = QJsonDocument::fromJson(data, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        const QString why = parseError.error != QJsonParseError::NoError
                                ? parseError.errorString()
                                : QStringLiteral("root value is not an object");
        const QString warning = backupInvalid(why);
        if (error)
            *error = warning;
        m_settings = AppSettings::defaults();
        return false;
    }
    m_lastWarning.clear();
    m_settings = AppSettings::fromJson(doc.object());

    if (SecretStore::available()) {
        m_keyringAccounts.clear();
        for (StreamDestination &d : m_settings.stream.destinations) {
            if (!d.streamKey.isEmpty())
                continue;
            const QString account = SecretStore::accountFor(m_path, d.id);
            const QString key = SecretStore::lookup(account);
            if (!key.isEmpty()) {
                d.streamKey = key;
                m_keyringAccounts.insert(account);
            }
        }
        if (m_settings.stream.streamKey.isEmpty()) {
            const QString legacyAccount = SecretStore::accountFor(m_path, QStringLiteral("__legacy__"));
            const QString legacy = SecretStore::lookup(legacyAccount);
            if (!legacy.isEmpty()) {
                m_settings.stream.streamKey = legacy;
                m_keyringAccounts.insert(legacyAccount);
            } else if (const StreamDestination *d = activeStreamDestination(m_settings.stream)) {
                m_settings.stream.streamKey = d->streamKey;
            }
        }
    }
    return true;
}

bool SettingsStore::save(QString *error) const
{
    AppSettings disk = m_settings;
    const bool keyring = SecretStore::available();
    if (keyring) {
        const QString activeId = activeStreamDestination(disk.stream)
                                     ? activeStreamDestination(disk.stream)->id : QString();
        const QString legacyAccount = SecretStore::accountFor(m_path, QStringLiteral("__legacy__"));
        bool activeStored = false;
        QSet<QString> keep;
        for (StreamDestination &d : disk.stream.destinations) {
            const QString account = SecretStore::accountFor(m_path, d.id);
            if (d.streamKey.isEmpty()) {
                // A cleared key must also disappear from the keyring, otherwise
                // the next load would silently restore the old credential.
                if (m_keyringAccounts.contains(account))
                    SecretStore::clear(account);
                continue;
            }
            if (SecretStore::store(account, d.streamKey)) {
                keep.insert(account);
                if (d.id == activeId && d.streamKey == disk.stream.streamKey)
                    activeStored = true;
                d.streamKey.clear();
            }
        }
        // Destinations removed since the last save must not leave keyring entries.
        for (const QString &old : m_keyringAccounts) {
            if (old != legacyAccount && !keep.contains(old))
                SecretStore::clear(old);
        }
        if (!disk.stream.streamKey.isEmpty()) {
            if (activeStored) {
                disk.stream.streamKey.clear();
                if (m_keyringAccounts.contains(legacyAccount))
                    SecretStore::clear(legacyAccount);
            } else if (SecretStore::store(legacyAccount, disk.stream.streamKey)) {
                keep.insert(legacyAccount);
                disk.stream.streamKey.clear();
            }
        } else if (m_keyringAccounts.contains(legacyAccount)) {
            SecretStore::clear(legacyAccount);
        }
        m_keyringAccounts = keep;
    }
    const QByteArray data = QJsonDocument(disk.toJson()).toJson(QJsonDocument::Indented);
    if (!writeFileAtomic(m_path, data, 0600)) {
        if (error)
            *error = QStringLiteral("Cannot write %1").arg(m_path);
        return false;
    }
    return true;
}

} // namespace nb
