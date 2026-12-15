// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 7 unified profiles, per-game matching, profile import/export and
// profile switching. All profile data lives in AppSettings (the single
// settings store); stream keys are never written into a profile.
#include "app/AppController.h"

#include "core/Core.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QThread>
#include <QTimer>

#include <algorithm>

#ifndef Q_OS_WIN
#include <unistd.h>
#endif

namespace nb {
namespace {

QString cleanProfileId(const QString &name)
{
    QString id = name.toLower();
    id.replace(QRegularExpression(QStringLiteral("[^a-z0-9]+")), QStringLiteral("-"));
    id.remove(QRegularExpression(QStringLiteral("^-+|-+$")));
    return id.isEmpty() ? QStringLiteral("profile") : id.left(60);
}

QString videoSummary(const VideoSettings &v)
{
    return QStringLiteral("%1x%2 @ %3 FPS · %4 · %5")
        .arg(v.width).arg(v.height).arg(v.fps)
        .arg(codecName(v.codec), qualityName(v.quality));
}

QString profileSummaryFor(const UnifiedProfile &p)
{
    QStringList parts;
    if (p.hasRecording)
        parts << QStringLiteral("Record %1").arg(videoSummary(p.recordingVideo));
    if (p.hasStreaming)
        parts << QStringLiteral("Stream %1").arg(videoSummary(p.streamingVideo));
    if (p.hasVr)
        parts << QStringLiteral("VR %1").arg(videoSummary(p.vrVideo));
    if (parts.isEmpty())
        parts << profileTypeLabel(p.type);
    return parts.join(QStringLiteral(" · "));
}

QStringList humanAudioSummary(const AudioProfile &a)
{
    QStringList parts;
    if (a.desktopEnabled) parts << QStringLiteral("desktop audio");
    if (a.micEnabled) parts << QStringLiteral("microphone");
    if (a.appsEnabled) {
        QStringList enabled;
        for (const AppSelection &s : a.apps) {
            if (s.enabled)
                enabled << (s.display.isEmpty() ? s.appName : s.display);
        }
        parts << (enabled.isEmpty() ? QStringLiteral("applications") : enabled.join(QStringLiteral(", ")));
    }
    if (parts.isEmpty())
        parts << QStringLiteral("silent");
    return parts;
}

QVariantMap videoMap(const VideoSettings &v)
{
    return QVariantMap{
        {QStringLiteral("width"), v.width}, {QStringLiteral("height"), v.height},
        {QStringLiteral("fps"), v.fps}, {QStringLiteral("codec"), codecName(v.codec)},
        {QStringLiteral("codec_key"), v.codec == Codec::HEVC ? QStringLiteral("hevc") : QStringLiteral("h264")},
        {QStringLiteral("mode"), bitrateModeName(v.mode)},
        {QStringLiteral("mode_key"), v.mode == BitrateMode::Quality ? QStringLiteral("quality")
                                    : v.mode == BitrateMode::Auto ? QStringLiteral("auto")
                                    : v.mode == BitrateMode::Cbr ? QStringLiteral("cbr")
                                    : v.mode == BitrateMode::Vbr ? QStringLiteral("vbr")
                                                                 : QStringLiteral("manual")},
        {QStringLiteral("quality"), qualityName(v.quality)},
        {QStringLiteral("quality_key"), v.quality == QualityPreset::SmallFiles ? QStringLiteral("small")
                                         : v.quality == QualityPreset::Balanced ? QStringLiteral("balanced")
                                         : v.quality == QualityPreset::HighQuality ? QStringLiteral("high")
                                                                                   : QStringLiteral("maximum")},
        {QStringLiteral("bitrate_kbps"), v.bitrateKbps}, {QStringLiteral("ten_bit"), v.tenBit},
        {QStringLiteral("container"), QString()}, {QStringLiteral("summary"), videoSummary(v)}};
}

QVector<UnifiedProfile> builtInUnifiedProfiles(const HardwareCaps &caps, const AppSettings &base)
{
    QVector<UnifiedProfile> list;
    const bool hevc = caps.hardwareAvailable(Codec::HEVC) || caps.x265;
    auto baseVideo = [&](int w, int h, int fps, Codec codec, BitrateMode mode, QualityPreset quality,
                         int kbps) {
        VideoSettings v = base.recordingVideo;
        v.width = w;
        v.height = h;
        v.fps = fps;
        v.codec = codec;
        v.tenBit = false;
        v.colorFormat.clear();
        v.cropLeft = v.cropTop = v.cropRight = v.cropBottom = 0;
        v.aspectRatio = QStringLiteral("source");
        v.mode = mode;
        v.quality = quality;
        v.bitrateKbps = kbps;
        return v;
    };
    auto audioBase = [&](const AudioProfile &a, bool includeDiscordOnly) {
        AudioProfile p = a;
        p.trackCount = std::clamp(p.trackCount, 1, 4);
        p.appMode = AppRoutingMode::IncludeSelected;
        p.appsEnabled = true;
        p.desktopEnabled = false;
        p.micEnabled = true;
        p.micMuted = false;
        p.apps.clear();
        AppSelection discord;
        discord.appName = QStringLiteral("Discord");
        discord.display = QStringLiteral("Discord");
        discord.enabled = includeDiscordOnly;
        discord.volume = 1.0;
        p.apps.append(discord);
        return p;
    };
    {
        UnifiedProfile p;
        p.id = QStringLiteral("gaming-4k");
        p.name = QStringLiteral("Gaming 4K");
        p.category = QStringLiteral("Gaming");
        p.note = QStringLiteral("Recording at 4K 60 FPS, HEVC when available, high quality. Streaming stays off.");
        p.type = QStringLiteral("recording");
        p.builtin = true;
        p.hasRecording = true;
        p.container = base.container;
        p.remuxToMp4 = base.remuxToMp4;
        p.recordingVideo = baseVideo(3840, 2160, 60, hevc ? Codec::HEVC : Codec::H264,
                                     BitrateMode::Quality, QualityPreset::HighQuality, 45000);
        p.recordingAudio = base.recordingAudio;
        list.append(p);
        (void)audioBase;
    }
    {
        UnifiedProfile p;
        p.id = QStringLiteral("vr-gaming");
        p.name = QStringLiteral("VR Gaming");
        p.category = QStringLiteral("VR");
        p.note = QStringLiteral("WiVRn mirror capture, VR recording at 4K 60 FPS HEVC, VR game and microphone audio.");
        p.type = QStringLiteral("vr");
        p.builtin = true;
        p.hasVr = true;
        p.vrEnabled = true;
        p.vrPreferredRuntime = QStringLiteral("auto");
        p.vrCaptureSource = QStringLiteral("mirror");
        p.vrMirrorSource = QStringLiteral("VR mirror (WiVRn)");
        p.vrRecordMirrorWhileStreaming = true;
        p.vrVideo = baseVideo(3840, 2160, 60, hevc ? Codec::HEVC : Codec::H264,
                              BitrateMode::Quality, QualityPreset::HighQuality, 45000);
        p.recordingVideo = p.vrVideo;
        p.hasRecording = false;
        p.recordingAudio = base.recordingAudio;
        p.recordingAudio.appsEnabled = true;
        p.recordingAudio.micEnabled = true;
        p.recordingAudio.micMuted = false;
        p.streamingAudio = base.streamingAudio;
        p.vrGameAudioRecording = true;
        p.vrGameAudioStreaming = true;
        p.vrHeadsetMicRecording = true;
        p.vrHeadsetMicStreaming = false;
        p.vrVirtualSpeakerRecording = true;
        p.vrVirtualSpeakerStreaming = true;
        list.append(p);
    }
    {
        UnifiedProfile p;
        p.id = QStringLiteral("vr-streaming");
        p.name = QStringLiteral("VR Streaming");
        p.category = QStringLiteral("VR");
        p.note = QStringLiteral("VR recording at 4K 60 FPS HEVC while streaming at 1440p 60 FPS H.264 with separate audio mixes.");
        p.type = QStringLiteral("combined");
        p.builtin = true;
        p.hasVr = true;
        p.vrEnabled = true;
        p.vrPreferredRuntime = QStringLiteral("auto");
        p.vrCaptureSource = QStringLiteral("mirror");
        p.vrMirrorSource = QStringLiteral("VR mirror (WiVRn)");
        p.vrRecordMirrorWhileStreaming = true;
        p.vrVideo = baseVideo(3840, 2160, 60, hevc ? Codec::HEVC : Codec::H264,
                              BitrateMode::Quality, QualityPreset::HighQuality, 45000);
        p.hasRecording = true;
        p.recordingVideo = p.vrVideo;
        p.recordingAudio = audioBase(base.recordingAudio, true);
        p.hasStreaming = true;
        p.streamingVideo = baseVideo(2560, 1440, 60, Codec::H264, BitrateMode::Cbr,
                                     QualityPreset::Balanced, 8000);
        p.streamingVideo.keyframeSeconds = 2;
        p.streamingAudio = audioBase(base.streamingAudio, false);
        p.stream = base.stream;
        p.stream.streamKey.clear();
        for (StreamDestination &d : p.stream.destinations)
            d.streamKey.clear();
        p.vrGameAudioRecording = true;
        p.vrGameAudioStreaming = true;
        p.vrHeadsetMicRecording = true;
        p.vrHeadsetMicStreaming = true;
        p.vrVirtualSpeakerRecording = true;
        p.vrVirtualSpeakerStreaming = true;
        list.append(p);
    }
    {
        UnifiedProfile p;
        p.id = QStringLiteral("small-file");
        p.name = QStringLiteral("Small File Recording");
        p.category = QStringLiteral("Storage");
        p.note = QStringLiteral("1080p 30 FPS with quality-based encoding and small-file quality. Uses HEVC when supported.");
        p.type = QStringLiteral("recording");
        p.builtin = true;
        p.hasRecording = true;
        p.recordingVideo = baseVideo(1920, 1080, 30, hevc ? Codec::HEVC : Codec::H264,
                                     BitrateMode::Quality, QualityPreset::SmallFiles, 6000);
        p.recordingAudio = base.recordingAudio;
        list.append(p);
    }
    {
        UnifiedProfile p;
        p.id = QStringLiteral("streaming");
        p.name = QStringLiteral("Streaming");
        p.category = QStringLiteral("Streaming");
        p.note = QStringLiteral("Streaming-focused: 1080p 60 FPS H.264 CBR, 6000 kbit/s, automatic reconnect and an audio mix with game, microphone and applications.");
        p.type = QStringLiteral("streaming");
        p.builtin = true;
        p.hasStreaming = true;
        p.streamingVideo = baseVideo(1920, 1080, 60, Codec::H264, BitrateMode::Cbr,
                                     QualityPreset::Balanced, 6000);
        p.streamingVideo.maxBitrateKbps = 6000;
        p.streamingAudio = base.streamingAudio;
        p.streamingAudio.appsEnabled = true;
        p.streamingAudio.micEnabled = true;
        p.streamingAudio.desktopEnabled = true;
        p.stream = base.stream;
        p.stream.streamKey.clear();
        for (StreamDestination &d : p.stream.destinations)
            d.streamKey.clear();
        p.stream.autoReconnect = true;
        p.stream.reconnectMaxAttempts = std::max(1, base.stream.reconnectMaxAttempts);
        list.append(p);
    }
    return list;
}

bool fieldContains(const QString &haystack, const QString &pattern)
{
    return !pattern.isEmpty() && haystack.contains(pattern, Qt::CaseInsensitive);
}

bool assignmentMatches(const GameProfileAssignment &g, const QVariantMap &app)
{
    if (!g.enabled || g.pattern.trimmed().isEmpty())
        return false;
    const QString name = app.value(QStringLiteral("name")).toString();
    const QString process = app.value(QStringLiteral("process")).toString();
    const QString exe = app.value(QStringLiteral("exe")).toString();
    const QString appId = app.value(QStringLiteral("app_id")).toString();
    if (g.matchType == QStringLiteral("regex")) {
        const QRegularExpression re(g.pattern,
                                    QRegularExpression::CaseInsensitiveOption
                                        | QRegularExpression::UseUnicodePropertiesOption);
        if (!re.isValid())
            return false;
        return re.match(name).hasMatch() || re.match(process).hasMatch()
               || re.match(exe).hasMatch() || re.match(appId).hasMatch();
    }
    if (g.matchType == QStringLiteral("process"))
        return fieldContains(process, g.pattern) || fieldContains(name, g.pattern);
    if (g.matchType == QStringLiteral("exe"))
        return fieldContains(exe, g.pattern) || fieldContains(QFileInfo(exe).fileName(), g.pattern);
    if (g.matchType == QStringLiteral("app_id"))
        return fieldContains(appId, g.pattern) || fieldContains(name, g.pattern);
    // "name" is the default; accept the application name and process name so a
    // user can write "Roblox" even when the executable is RobloxPlayer.
    return fieldContains(name, g.pattern) || fieldContains(process, g.pattern)
           || fieldContains(appId, g.pattern);
}

bool isSystemProcess(const QString &name)
{
    static const QStringList skip{
        QStringLiteral("systemd"), QStringLiteral("kwin_wayland"), QStringLiteral("plasmashell"),
        QStringLiteral("kded6"), QStringLiteral("ksmserver"), QStringLiteral("kglobalacceld"),
        QStringLiteral("polkitd"), QStringLiteral("pipewire"), QStringLiteral("wireplumber"),
        QStringLiteral("pipewire-pulse"), QStringLiteral("dbus-daemon"), QStringLiteral("dbus-broker"),
        QStringLiteral("xdg-desktop-portal"), QStringLiteral("xdg-desktop-portal-kde"),
        QStringLiteral("wivrn-server"), QStringLiteral("wivrn-dashboard"), QStringLiteral("nebula"),
        QStringLiteral("Xwayland"), QStringLiteral("dbus-launch"), QStringLiteral("at-spi-bus-launcher"),
        QStringLiteral("kaccess"), QStringLiteral("kactivitymanagerd"), QStringLiteral("klipper"),
        QStringLiteral("xdg-document-portal"), QStringLiteral("xdg-permission-store"),
        QStringLiteral("gvfsd"), QStringLiteral("ssh-agent"), QStringLiteral("gnome-keyring-daemon"),
        QStringLiteral("bash"), QStringLiteral("zsh"), QStringLiteral("fish"), QStringLiteral("sh")};
    const QString n = name.toLower();
    if (n.isEmpty() || n.startsWith(QStringLiteral("kworker")) || n.startsWith(QStringLiteral("ksoftirq")))
        return true;
    for (const QString &s : skip) {
        if (n == s.toLower())
            return true;
    }
    return false;
}

QMap<QString, QVariantMap> scanProcApplications()
{
    QMap<QString, QVariantMap> apps;
#ifndef Q_OS_WIN
    const QDir proc(QStringLiteral("/proc"));
    const QStringList dirs = proc.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    const qint64 selfPid = QCoreApplication::applicationPid();
    const uint selfUid = getuid();
    for (const QString &d : dirs) {
        bool ok = false;
        const qint64 pid = d.toLongLong(&ok);
        if (!ok || pid <= 1 || pid == selfPid)
            continue;
        QFileInfo fi(QStringLiteral("/proc/") + d);
        if (fi.ownerId() != selfUid)
            continue;
        QFile commFile(QStringLiteral("/proc/") + d + QStringLiteral("/comm"));
        if (!commFile.open(QIODevice::ReadOnly))
            continue;
        const QString process = QString::fromUtf8(commFile.readLine()).trimmed().left(64);
        commFile.close();
        if (isSystemProcess(process))
            continue;
        QString exe = QFileInfo(QStringLiteral("/proc/") + d + QStringLiteral("/exe")).symLinkTarget();
        if (exe.endsWith(QStringLiteral(" (deleted)")))
            exe.chop(10);
        QFile cmdFile(QStringLiteral("/proc/") + d + QStringLiteral("/cmdline"));
        QString cmdName;
        if (cmdFile.open(QIODevice::ReadOnly)) {
            const QByteArray cmd = cmdFile.read(4096);
            const int nul = cmd.indexOf('\0');
            cmdName = QString::fromUtf8(nul > 0 ? cmd.left(nul) : cmd).trimmed();
        }
        if (exe.isEmpty() && cmdName.isEmpty())
            continue;
        QString name = QFileInfo(exe).fileName();
        if (name.isEmpty())
            name = cmdName.isEmpty() ? process : QFileInfo(cmdName).fileName();
        if (isSystemProcess(name) || isSystemProcess(process))
            continue;
        if (apps.contains(QString::number(pid)))
            continue;
        QVariantMap row;
        row[QStringLiteral("name")] = name;
        row[QStringLiteral("process")] = process;
        row[QStringLiteral("exe")] = exe;
        row[QStringLiteral("app_id")] = exe.isEmpty() ? process : exe;
        row[QStringLiteral("pid")] = double(pid);
        row[QStringLiteral("vr")] = false;
        row[QStringLiteral("kind")] = QStringLiteral("process");
        row[QStringLiteral("game")] = false;
        row[QStringLiteral("cmdline")] = cmdName;
        apps.insert(QString::number(pid), row);
    }
#endif
    return apps;
}

} // namespace

QVector<UnifiedProfile> AppController::allUnifiedProfilesInternal() const
{
    QVector<UnifiedProfile> all = builtInUnifiedProfiles(m_capsReady ? m_caps : HardwareCaps{}, m_settings);
    for (UnifiedProfile p : m_settings.unifiedProfiles) {
        p.builtin = false;
        all.append(p);
    }
    return all;
}

QVariantList AppController::unifiedProfiles() const
{
    QVariantList list;
    for (const UnifiedProfile &p : allUnifiedProfilesInternal())
        list.append(unifiedProfileInfo(p.id));
    return list;
}

QVariantMap AppController::unifiedProfileInfo(const QString &idOrName) const
{
    const QVector<UnifiedProfile> all = allUnifiedProfilesInternal();
    const UnifiedProfile *found = findUnifiedProfile(all, idOrName);
    if (!found)
        return {};
    const UnifiedProfile &p = *found;
    QVariantMap m;
    m[QStringLiteral("id")] = p.id;
    m[QStringLiteral("name")] = p.name;
    m[QStringLiteral("note")] = p.note;
    m[QStringLiteral("description")] = p.note;
    m[QStringLiteral("category")] = p.category.isEmpty() ? QStringLiteral("Uncategorised") : p.category;
    m[QStringLiteral("type")] = p.type;
    m[QStringLiteral("type_label")] = profileTypeLabel(p.type);
    m[QStringLiteral("builtin")] = p.builtin;
    m[QStringLiteral("has_recording")] = p.hasRecording;
    m[QStringLiteral("has_streaming")] = p.hasStreaming;
    m[QStringLiteral("has_vr")] = p.hasVr;
    m[QStringLiteral("active")] = !m_settings.activeProfileId.isEmpty()
                                  && p.id == m_settings.activeProfileId;
    m[QStringLiteral("is_default")] = p.id == m_settings.defaultProfileId;
    QDateTime used = p.lastUsedAt;
    if (m_profileLastUsed.contains(p.id))
        used = m_profileLastUsed.value(p.id);
    m[QStringLiteral("last_used_at")] = used.isValid() ? used.toString(Qt::ISODate) : QString();
    if (p.hasRecording) {
        m[QStringLiteral("recording")] = QVariantMap{
            {QStringLiteral("video"), videoMap(p.recordingVideo)},
            {QStringLiteral("audio"), humanAudioSummary(p.recordingAudio).join(QStringLiteral(", "))},
            {QStringLiteral("destination"), p.recordingsDir.isEmpty() ? QStringLiteral("Current recordings folder") : p.recordingsDir},
            {QStringLiteral("container"), p.container},
            {QStringLiteral("summary"), videoSummary(p.recordingVideo)}};
    }
    if (p.hasStreaming) {
        const StreamDestination *dest = activeStreamDestination(p.stream);
        m[QStringLiteral("streaming")] = QVariantMap{
            {QStringLiteral("video"), videoMap(p.streamingVideo)},
            {QStringLiteral("audio"), humanAudioSummary(p.streamingAudio).join(QStringLiteral(", "))},
            {QStringLiteral("destination"), dest ? dest->name : QStringLiteral("Current active destination")},
            {QStringLiteral("summary"), videoSummary(p.streamingVideo)}};
    }
    if (p.hasVr) {
        m[QStringLiteral("vr")] = QVariantMap{
            {QStringLiteral("enabled"), p.vrEnabled},
            {QStringLiteral("preferred_runtime"), p.vrPreferredRuntime},
            {QStringLiteral("capture_source"), p.vrCaptureSource},
            {QStringLiteral("mirror_source"), p.vrMirrorSource},
            {QStringLiteral("video"), videoMap(p.vrVideo)},
            {QStringLiteral("game_audio_recording"), p.vrGameAudioRecording},
            {QStringLiteral("game_audio_streaming"), p.vrGameAudioStreaming},
            {QStringLiteral("headset_mic_recording"), p.vrHeadsetMicRecording},
            {QStringLiteral("headset_mic_streaming"), p.vrHeadsetMicStreaming},
            {QStringLiteral("summary"), videoSummary(p.vrVideo)}};
    }
    QStringList assigned;
    for (const GameProfileAssignment &g : m_settings.gameAssignments) {
        if (g.profileId == p.id && g.enabled)
            assigned << g.application;
    }
    m[QStringLiteral("assigned_applications")] = assigned;
    m[QStringLiteral("summary")] = profileSummaryFor(p);
    m[QStringLiteral("profile_json")] = unifiedProfileToJson(p).toVariantMap();
    return m;
}

QString AppController::activeProfileName() const
{
    if (m_settings.activeProfileId.isEmpty())
        return QStringLiteral("Custom setup");
    const QVariantMap info = unifiedProfileInfo(m_settings.activeProfileId);
    return info.isEmpty() ? QStringLiteral("Custom setup")
                          : info.value(QStringLiteral("name")).toString();
}

QVariantList AppController::gameProfileAssignments() const
{
    QVariantList list;
    for (const GameProfileAssignment &g : m_settings.gameAssignments) {
        QVariantMap m;
        m[QStringLiteral("id")] = g.id;
        m[QStringLiteral("application")] = g.application;
        m[QStringLiteral("match_type")] = g.matchType;
        m[QStringLiteral("pattern")] = g.pattern;
        m[QStringLiteral("profile_id")] = g.profileId;
        const QVariantMap pi = unifiedProfileInfo(g.profileId);
        m[QStringLiteral("profile_name")] = pi.value(QStringLiteral("name"), g.profileId).toString();
        m[QStringLiteral("enabled")] = g.enabled;
        m[QStringLiteral("priority")] = g.priority;
        m[QStringLiteral("auto_start_recording")] = g.autoStartRecording;
        m[QStringLiteral("auto_start_streaming")] = g.autoStartStreaming;
        bool running = false;
        QStringList instances;
        for (const QVariantMap &app : m_runningApplications) {
            if (assignmentMatches(g, app)) {
                running = true;
                instances << QStringLiteral("%1 (pid %2)")
                                 .arg(app.value(QStringLiteral("name")).toString())
                                 .arg(qint64(app.value(QStringLiteral("pid")).toDouble()));
            }
        }
        m[QStringLiteral("running")] = running;
        m[QStringLiteral("instances")] = instances;
        list.append(m);
    }
    return list;
}

bool AppController::createUnifiedProfile(const QString &nameIn, const QString &typeIn,
                                         const QString &categoryIn, const QString &noteIn,
                                         const QString &baseId, QString *error)
{
    const QString name = nameIn.trimmed();
    if (name.isEmpty()) {
        if (error) *error = QStringLiteral("A profile name is required.");
        return false;
    }
    const QString type = typeIn.trimmed().isEmpty() ? QStringLiteral("combined")
                                                    : typeIn.trimmed().toLower();
    if (!profileTypes().contains(type)) {
        if (error) *error = QStringLiteral("Profile type must be combined, recording, streaming or vr.");
        return false;
    }
    const QVector<UnifiedProfile> all = allUnifiedProfilesInternal();
    for (const UnifiedProfile &p : all) {
        if (p.name.compare(name, Qt::CaseInsensitive) == 0) {
            if (error) *error = QStringLiteral("A profile named '%1' already exists.").arg(name);
            return false;
        }
    }
    UnifiedProfile p;
    QString id = cleanProfileId(name);
    {
        QString unique = id;
        int n = 2;
        while (findUnifiedProfile(all, unique) != nullptr
               || findUnifiedProfile(m_settings.unifiedProfiles, unique) != nullptr) {
            unique = id + QStringLiteral("-%1").arg(n++);
        }
        p.id = unique;
    }
    p.name = name;
    p.note = noteIn.trimmed();
    p.category = categoryIn.trimmed();
    p.type = type;
    p.builtin = false;
    p.createdAt = QDateTime::currentDateTimeUtc();

    const UnifiedProfile *base = nullptr;
    if (!baseId.trimmed().isEmpty()) {
        base = findUnifiedProfile(all, baseId);
        if (!base) {
            if (error) *error = QStringLiteral("Base profile not found: %1").arg(baseId);
            return false;
        }
        const QString keepId = p.id, keepName = p.name, keepNote = p.note;
        const QString keepCategory = p.category, keepType = p.type;
        const QDateTime keepCreated = p.createdAt;
        p = *base;
        p.id = keepId;
        p.name = keepName;
        p.note = keepNote;
        p.category = keepCategory;
        p.type = keepType;
        p.createdAt = keepCreated;
        p.builtin = false;
        p.lastUsedAt = QDateTime();
        if (!base->builtin) {
            // Base may come from a user profile; copy all data including timestamps.
        }
    } else {
        const AppSettings &s = m_settings;
        const bool wantRecording = type == QStringLiteral("recording") || type == QStringLiteral("combined");
        const bool wantStreaming = type == QStringLiteral("streaming") || type == QStringLiteral("combined");
        const bool wantVr = type == QStringLiteral("vr") || type == QStringLiteral("combined");
        if (wantRecording) {
            p.hasRecording = true;
            p.recordingsDir = s.recordingsDir;
            p.container = s.container;
            p.remuxToMp4 = s.remuxToMp4;
            p.recordingVideo = s.recordingVideo;
            p.recordingAudio = s.recordingAudio;
        }
        if (wantStreaming) {
            p.hasStreaming = true;
            p.streamingVideo = s.streamingVideo;
            p.streamingAudio = s.streamingAudio;
            p.stream = s.stream;
            p.stream.streamKey.clear();
            for (StreamDestination &d : p.stream.destinations)
                d.streamKey.clear();
        }
        if (wantVr) {
            p.hasVr = true;
            p.vrEnabled = s.vr.enabled || type == QStringLiteral("vr");
            p.vrPreferredRuntime = s.vr.preferredRuntime;
            p.vrCaptureSource = s.vr.captureSourcePreference;
            p.vrMirrorSource = s.vr.mirror.label;
            p.vrRecordMirrorWhileStreaming = s.vr.recordMirrorWhileStreaming;
            p.vrVideo = s.vr.video;
            p.vrGameAudioRecording = s.vr.gameAudioRecording;
            p.vrGameAudioStreaming = s.vr.gameAudioStreaming;
            p.vrHeadsetMicRecording = s.vr.headsetMicRecording;
            p.vrHeadsetMicStreaming = s.vr.headsetMicStreaming;
            p.vrVirtualSpeakerRecording = s.vr.virtualSpeakerRecording;
            p.vrVirtualSpeakerStreaming = s.vr.virtualSpeakerStreaming;
            if (type == QStringLiteral("vr") && !p.hasRecording) {
                p.recordingVideo = p.vrVideo;
                p.recordingAudio = s.recordingAudio;
                p.streamingAudio = s.streamingAudio;
            }
        }
    }
    // Profiles never contain stream keys, even if copied from live settings.
    p.stream.streamKey.clear();
    for (StreamDestination &d : p.stream.destinations)
        d.streamKey.clear();
    AppSettings next = m_settings;
    next.unifiedProfiles.append(p);
    applySettings(next);
    emit profilesChanged();
    logInfo(QStringLiteral("profiles"), QStringLiteral("created profile '%1' (%2)").arg(p.name, p.id));
    return true;
}

bool AppController::updateUnifiedProfile(const QString &idOrName, const QVariantMap &patch,
                                         QString *error)
{
    int index = -1;
    for (int i = 0; i < m_settings.unifiedProfiles.size(); ++i) {
        const UnifiedProfile &p = m_settings.unifiedProfiles.at(i);
        if (p.id.compare(idOrName, Qt::CaseInsensitive) == 0
            || p.name.compare(idOrName, Qt::CaseInsensitive) == 0) {
            index = i;
            break;
        }
    }
    if (index < 0) {
        if (error) *error = QStringLiteral("Profile not found or built-in profiles cannot be edited: %1").arg(idOrName);
        return false;
    }
    UnifiedProfile p = m_settings.unifiedProfiles.at(index);
    const bool fromCurrent = patch.value(QStringLiteral("from_current")).toBool();
    if (patch.contains(QStringLiteral("name"))) {
        const QString name = patch.value(QStringLiteral("name")).toString().trimmed();
        if (name.isEmpty()) {
            if (error) *error = QStringLiteral("A profile name is required.");
            return false;
        }
        for (const UnifiedProfile &q : allUnifiedProfilesInternal()) {
            if (q.id != p.id && q.name.compare(name, Qt::CaseInsensitive) == 0) {
                if (error) *error = QStringLiteral("A profile named '%1' already exists.").arg(name);
                return false;
            }
        }
        p.name = name;
    }
    if (patch.contains(QStringLiteral("note")) || patch.contains(QStringLiteral("description")))
        p.note = patch.contains(QStringLiteral("note"))
                     ? patch.value(QStringLiteral("note")).toString().trimmed()
                     : patch.value(QStringLiteral("description")).toString().trimmed();
    if (patch.contains(QStringLiteral("category")))
        p.category = patch.value(QStringLiteral("category")).toString().trimmed();
    if (patch.contains(QStringLiteral("type"))) {
        const QString t = patch.value(QStringLiteral("type")).toString().trimmed().toLower();
        if (!profileTypes().contains(t)) {
            if (error) *error = QStringLiteral("Profile type must be combined, recording, streaming or vr.");
            return false;
        }
        p.type = t;
    }
    if (fromCurrent) {
        const AppSettings &s = m_settings;
        if (p.type == QStringLiteral("recording") || p.type == QStringLiteral("combined")) {
            p.hasRecording = true;
            p.recordingsDir = s.recordingsDir;
            p.container = s.container;
            p.remuxToMp4 = s.remuxToMp4;
            p.recordingVideo = s.recordingVideo;
            p.recordingAudio = s.recordingAudio;
        }
        if (p.type == QStringLiteral("streaming") || p.type == QStringLiteral("combined") || p.hasStreaming) {
            if (p.type != QStringLiteral("recording"))
                p.hasStreaming = true;
            p.streamingVideo = s.streamingVideo;
            p.streamingAudio = s.streamingAudio;
            p.stream = s.stream;
            p.stream.streamKey.clear();
            for (StreamDestination &d : p.stream.destinations)
                d.streamKey.clear();
        }
        if (p.type == QStringLiteral("vr") || p.type == QStringLiteral("combined") || p.hasVr) {
            if (p.type == QStringLiteral("vr") || p.type == QStringLiteral("combined"))
                p.hasVr = true;
            p.vrEnabled = s.vr.enabled;
            p.vrPreferredRuntime = s.vr.preferredRuntime;
            p.vrCaptureSource = s.vr.captureSourcePreference;
            p.vrMirrorSource = s.vr.mirror.label;
            p.vrRecordMirrorWhileStreaming = s.vr.recordMirrorWhileStreaming;
            p.vrVideo = s.vr.video;
            p.vrGameAudioRecording = s.vr.gameAudioRecording;
            p.vrGameAudioStreaming = s.vr.gameAudioStreaming;
            p.vrHeadsetMicRecording = s.vr.headsetMicRecording;
            p.vrHeadsetMicStreaming = s.vr.headsetMicStreaming;
            p.vrVirtualSpeakerRecording = s.vr.virtualSpeakerRecording;
            p.vrVirtualSpeakerStreaming = s.vr.virtualSpeakerStreaming;
            if (p.type == QStringLiteral("vr")) {
                // A VR profile's mirror recording uses the refreshed VR video plus
                // the current recording/streaming audio mixes.
                p.recordingVideo = s.vr.video;
                p.recordingAudio = s.recordingAudio;
                p.streamingAudio = s.streamingAudio;
            }
        }
    }
    if (patch.contains(QStringLiteral("recording")) && patch.value(QStringLiteral("recording")).toMap().contains(QStringLiteral("recordings_dir")))
        p.recordingsDir = patch.value(QStringLiteral("recording")).toMap().value(QStringLiteral("recordings_dir")).toString();
    p.builtin = false;
    AppSettings next = m_settings;
    next.unifiedProfiles[index] = p;
    applySettings(next);
    emit profilesChanged();
    return true;
}

bool AppController::duplicateUnifiedProfile(const QString &idOrName, const QString &newNameIn,
                                            QString *error)
{
    const QString newName = newNameIn.trimmed();
    if (newName.isEmpty()) {
        if (error) *error = QStringLiteral("A new profile name is required.");
        return false;
    }
    const QVector<UnifiedProfile> all = allUnifiedProfilesInternal();
    const UnifiedProfile *source = findUnifiedProfile(all, idOrName);
    if (!source) {
        if (error) *error = QStringLiteral("Profile not found: %1").arg(idOrName);
        return false;
    }
    for (const UnifiedProfile &p : all) {
        if (p.name.compare(newName, Qt::CaseInsensitive) == 0) {
            if (error) *error = QStringLiteral("A profile named '%1' already exists.").arg(newName);
            return false;
        }
    }
    UnifiedProfile copy = *source;
    const QString baseId = cleanProfileId(newName);
    QString id = baseId;
    int n = 2;
    while (findUnifiedProfile(all, id) != nullptr || findUnifiedProfile(m_settings.unifiedProfiles, id) != nullptr)
        id = baseId + QStringLiteral("-%1").arg(n++);
    copy.id = id;
    copy.name = newName;
    copy.note = source->note.isEmpty() ? QStringLiteral("Copy of %1").arg(source->name)
                                       : source->note;
    copy.builtin = false;
    copy.createdAt = QDateTime::currentDateTimeUtc();
    copy.lastUsedAt = QDateTime();
    AppSettings next = m_settings;
    next.unifiedProfiles.append(copy);
    applySettings(next);
    emit profilesChanged();
    return true;
}

bool AppController::deleteUnifiedProfile(const QString &idOrName, QString *error)
{
    int index = -1;
    for (int i = 0; i < m_settings.unifiedProfiles.size(); ++i) {
        const UnifiedProfile &p = m_settings.unifiedProfiles.at(i);
        if (p.id.compare(idOrName, Qt::CaseInsensitive) == 0
            || p.name.compare(idOrName, Qt::CaseInsensitive) == 0) {
            index = i;
            break;
        }
    }
    if (index < 0) {
        if (error) *error = QStringLiteral("Profile not found or built-in profiles cannot be deleted: %1").arg(idOrName);
        return false;
    }
    const QString id = m_settings.unifiedProfiles.at(index).id;
    AppSettings next = m_settings;
    next.unifiedProfiles.removeAt(index);
    if (next.activeProfileId == id)
        next.activeProfileId.clear();
    if (next.defaultProfileId == id)
        next.defaultProfileId.clear();
    QVector<GameProfileAssignment> kept;
    for (const GameProfileAssignment &g : next.gameAssignments) {
        if (g.profileId != id)
            kept.append(g);
    }
    next.gameAssignments = kept;
    applySettings(next);
    m_profileLastUsed.remove(id);
    emit profilesChanged();
    return true;
}

bool AppController::renameUnifiedProfile(const QString &idOrName, const QString &newNameIn,
                                         QString *error)
{
    const QString newName = newNameIn.trimmed();
    if (newName.isEmpty()) {
        if (error) *error = QStringLiteral("A new profile name is required.");
        return false;
    }
    QVariantMap patch;
    patch[QStringLiteral("name")] = newName;
    return updateUnifiedProfile(idOrName, patch, error);
}

bool AppController::setDefaultUnifiedProfile(const QString &idOrName, QString *error)
{
    const QVector<UnifiedProfile> all = allUnifiedProfilesInternal();
    const UnifiedProfile *p = findUnifiedProfile(all, idOrName);
    if (!p) {
        if (error) *error = QStringLiteral("Profile not found: %1").arg(idOrName);
        return false;
    }
    AppSettings next = m_settings;
    next.defaultProfileId = p->id;
    applySettings(next);
    emit profilesChanged();
    return true;
}

QString AppController::exportUnifiedProfileJson(const QString &idOrName, QString *error) const
{
    const QVector<UnifiedProfile> all = allUnifiedProfilesInternal();
    const UnifiedProfile *p = findUnifiedProfile(all, idOrName);
    if (!p) {
        if (error) *error = QStringLiteral("Profile not found: %1").arg(idOrName);
        return {};
    }
    QJsonObject wrapper;
    wrapper[QStringLiteral("format")] = QStringLiteral("nebula-profile");
    wrapper[QStringLiteral("version")] = 1;
    wrapper[QStringLiteral("exported_at")] = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    wrapper[QStringLiteral("profile")] = unifiedProfileToJson(*p);
    wrapper[QStringLiteral("secrets_omitted")] = true;
    return QString::fromUtf8(QJsonDocument(wrapper).toJson(QJsonDocument::Indented));
}

bool AppController::importUnifiedProfileJson(const QString &json, bool overwrite,
                                             QString *importedId, bool *replaced,
                                             QString *error)
{
    if (replaced) *replaced = false;
    QJsonParseError parse{};
    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8(), &parse);
    if (parse.error != QJsonParseError::NoError || !doc.isObject()) {
        if (error) *error = QStringLiteral("Profile import must be a JSON object: %1").arg(parse.errorString());
        return false;
    }
    QJsonObject o = doc.object();
    if (o.contains(QStringLiteral("format")) && o.value(QStringLiteral("format")).toString() != QStringLiteral("nebula-profile")) {
        if (error) *error = QStringLiteral("Unsupported profile format: %1").arg(o.value(QStringLiteral("format")).toString());
        return false;
    }
    if (o.contains(QStringLiteral("profile")) && o.value(QStringLiteral("profile")).isObject())
        o = o.value(QStringLiteral("profile")).toObject();
    UnifiedProfile p;
    QString parseError;
    if (!unifiedProfileFromJson(o, &p, &parseError)) {
        if (error) *error = parseError;
        return false;
    }
    const QVector<UnifiedProfile> all = allUnifiedProfilesInternal();
    for (const UnifiedProfile &q : all) {
        if (q.builtin && (q.name.compare(p.name, Qt::CaseInsensitive) == 0
                          || q.id.compare(p.id, Qt::CaseInsensitive) == 0)) {
            if (error) *error = QStringLiteral("The imported profile name conflicts with built-in profile '%1'.").arg(q.name);
            return false;
        }
    }
    int existing = -1;
    for (int i = 0; i < m_settings.unifiedProfiles.size(); ++i) {
        const UnifiedProfile &q = m_settings.unifiedProfiles.at(i);
        if ((!p.id.isEmpty() && q.id.compare(p.id, Qt::CaseInsensitive) == 0)
            || q.name.compare(p.name, Qt::CaseInsensitive) == 0) {
            existing = i;
            break;
        }
    }
    AppSettings next = m_settings;
    if (existing >= 0) {
        if (!overwrite) {
            if (error) *error = QStringLiteral("A profile named '%1' already exists. Confirm replacement to overwrite it.").arg(p.name);
            return false;
        }
        p.id = next.unifiedProfiles.at(existing).id;
        p.createdAt = next.unifiedProfiles.at(existing).createdAt;
        next.unifiedProfiles[existing] = p;
        if (replaced) *replaced = true;
    } else {
        if (p.id.isEmpty())
            p.id = cleanProfileId(p.name);
        QString base = p.id;
        int n = 2;
        bool duplicate = false;
        do {
            duplicate = false;
            for (const UnifiedProfile &q : all) {
                if (q.id.compare(p.id, Qt::CaseInsensitive) == 0)
                    duplicate = true;
            }
            for (const UnifiedProfile &q : next.unifiedProfiles) {
                if (q.id.compare(p.id, Qt::CaseInsensitive) == 0)
                    duplicate = true;
            }
            if (duplicate)
                p.id = base + QStringLiteral("-%1").arg(n++);
        } while (duplicate);
        p.builtin = false;
        next.unifiedProfiles.append(p);
    }
    p.stream.streamKey.clear();
    for (StreamDestination &d : p.stream.destinations)
        d.streamKey.clear();
    applySettings(next);
    emit profilesChanged();
    if (importedId) *importedId = p.id;
    return true;
}

bool AppController::assignProfileToApplication(const QString &profileIdIn, const QString &applicationIn,
                                               const QString &matchTypeIn, const QString &patternIn,
                                               bool autoStartRecording, bool autoStartStreaming,
                                               int priority, QString *error)
{
    const QVector<UnifiedProfile> all = allUnifiedProfilesInternal();
    const UnifiedProfile *p = findUnifiedProfile(all, profileIdIn);
    if (!p) {
        if (error) *error = QStringLiteral("Profile not found: %1").arg(profileIdIn);
        return false;
    }
    QString pattern = patternIn.trimmed();
    const QString application = applicationIn.trimmed();
    if (pattern.isEmpty())
        pattern = application;
    if (pattern.isEmpty()) {
        if (error) *error = QStringLiteral("An application name or matching pattern is required.");
        return false;
    }
    const QString matchType = matchTypeIn.trimmed().isEmpty() ? QStringLiteral("name")
                                                              : matchTypeIn.trimmed().toLower();
    static const QStringList types{"name", "process", "exe", "app_id", "regex"};
    if (!types.contains(matchType)) {
        if (error) *error = QStringLiteral("match_type must be name, process, exe, app_id or regex.");
        return false;
    }
    if (matchType == QStringLiteral("regex")) {
        const QRegularExpression re(pattern);
        if (!re.isValid()) {
            if (error) *error = QStringLiteral("Invalid regular expression: %1").arg(re.errorString());
            return false;
        }
    }
    GameProfileAssignment g;
    g.profileId = p->id;
    g.application = application.isEmpty() ? pattern : application;
    g.matchType = matchType;
    g.pattern = pattern;
    g.enabled = true;
    g.priority = priority;
    g.autoStartRecording = autoStartRecording;
    g.autoStartStreaming = autoStartStreaming;
    AppSettings next = m_settings;
    // One rule per application: assigning again updates the existing rule
    // (including its auto-start flags and matching pattern).
    int existingIndex = -1;
    for (int i = 0; i < next.gameAssignments.size(); ++i) {
        const GameProfileAssignment &x = next.gameAssignments.at(i);
        if (x.application.compare(g.application, Qt::CaseInsensitive) == 0
            || x.pattern.compare(pattern, Qt::CaseInsensitive) == 0) {
            existingIndex = i;
            break;
        }
    }
    if (existingIndex >= 0) {
        g.id = next.gameAssignments.at(existingIndex).id;
        next.gameAssignments[existingIndex] = g;
    } else {
        const QString slug = cleanProfileId(g.application);
        g.id = QStringLiteral("game-%1").arg(slug);
        int n = 2;
        auto idExists = [&next](const QString &id) {
            for (const GameProfileAssignment &x : next.gameAssignments)
                if (x.id.compare(id, Qt::CaseInsensitive) == 0)
                    return true;
            return false;
        };
        while (idExists(g.id))
            g.id = QStringLiteral("game-%1-%2").arg(slug).arg(n++);
        next.gameAssignments.append(g);
    }
    applySettings(next);
    emit profilesChanged();
    refreshRunningApplications(true);
    logInfo(QStringLiteral("profiles"),
            QStringLiteral("assigned profile '%1' to application pattern '%2' (%3)")
                .arg(p->name, g.pattern, g.matchType));
    return true;
}

bool AppController::removeGameProfileAssignment(const QString &id, QString *error)
{
    int index = -1;
    for (int i = 0; i < m_settings.gameAssignments.size(); ++i) {
        if (m_settings.gameAssignments.at(i).id.compare(id, Qt::CaseInsensitive) == 0) {
            index = i;
            break;
        }
    }
    if (index < 0) {
        if (error) *error = QStringLiteral("Game profile assignment not found: %1").arg(id);
        return false;
    }
    AppSettings next = m_settings;
    next.gameAssignments.removeAt(index);
    applySettings(next);
    emit profilesChanged();
    refreshRunningApplications(true);
    return true;
}

bool AppController::setGameProfileAssignment(const QString &applicationIn, const QString &profileIdIn,
                                             QString *error)
{
    const QString application = applicationIn.trimmed();
    if (application.isEmpty()) {
        if (error) *error = QStringLiteral("An application name is required.");
        return false;
    }
    const QVector<UnifiedProfile> all = allUnifiedProfilesInternal();
    const UnifiedProfile *p = findUnifiedProfile(all, profileIdIn);
    if (!p) {
        if (error) *error = QStringLiteral("Profile not found: %1").arg(profileIdIn);
        return false;
    }
    AppSettings next = m_settings;
    bool found = false;
    for (GameProfileAssignment &g : next.gameAssignments) {
        if (g.application.compare(application, Qt::CaseInsensitive) == 0
            || g.pattern.compare(application, Qt::CaseInsensitive) == 0) {
            g.profileId = p->id;
            found = true;
            break;
        }
    }
    if (!found) {
        GameProfileAssignment g;
        g.id = QStringLiteral("game-%1").arg(cleanProfileId(application));
        int n = 2;
        while (std::any_of(next.gameAssignments.cbegin(), next.gameAssignments.cend(),
                           [&](const GameProfileAssignment &x) { return x.id == g.id; }))
            g.id = QStringLiteral("game-%1-%2").arg(cleanProfileId(application)).arg(n++);
        g.application = application;
        g.matchType = QStringLiteral("name");
        g.pattern = application;
        g.profileId = p->id;
        g.enabled = true;
        next.gameAssignments.append(g);
    }
    applySettings(next);
    emit profilesChanged();
    refreshRunningApplications(true);
    return true;
}

bool AppController::setAutoProfileSwitchingEnabled(bool enabled)
{
    if (m_settings.autoProfileSwitching == enabled)
        return true;
    AppSettings next = m_settings;
    next.autoProfileSwitching = enabled;
    applySettings(next);
    emit profilesChanged();
    if (enabled) {
        refreshRunningApplications(true);
    } else {
        // Disabling automatic switching always cancels a deferred game switch,
        // even when no automatic profile was activated yet. Otherwise stopping
        // the recording later could unexpectedly switch away from the current
        // profile.
        m_pendingProfileId.clear();
        m_pendingProfileIsRestore = false;
        m_activeGameSignature.clear();
        m_manualOverrideSignature.clear();
        if (!m_autoProfileId.isEmpty()) {
            // Do not leave the user stuck in an automatically selected profile.
            const QString restore = !m_previousProfileId.isEmpty() ? m_previousProfileId
                                                                   : m_settings.defaultProfileId;
            m_autoProfileId.clear();
            if (!restore.isEmpty() && restore != m_settings.activeProfileId
                && unifiedProfileInfo(restore).isEmpty() == false) {
                QString err;
                const bool outputsBusy = isRecording() || isStreaming() || m_pendingRecord
                                         || m_pendingStream || isBusy();
                bool done = false;
                if (!outputsBusy && activateUnifiedProfile(restore, &err, false)) {
                    done = true;
                } else if (outputsBusy || err.isEmpty() || err.startsWith(QStringLiteral("Stop "))) {
                    // Keep m_previousProfileId until the deferred restore runs.
                    m_pendingProfileId = restore;
                    m_pendingProfileIsRestore = true;
                    logInfo(QStringLiteral("profiles"),
                            QStringLiteral("restore of profile '%1' deferred until outputs stop").arg(restore));
                } else {
                    logWarn(QStringLiteral("profiles"), err);
                }
                // Keep m_previousProfileId only while a deferred restore is armed.
                if (done || !(m_pendingProfileIsRestore && m_pendingProfileId == restore))
                    m_previousProfileId.clear();
            } else {
                m_previousProfileId.clear();
            }
        } else {
            m_previousProfileId.clear();
        }
    }
    return true;
}

QVariantMap AppController::gameProfileForApplication(const QString &applicationIn) const
{
    const QString application = applicationIn.trimmed();
    if (application.isEmpty())
        return {};
    const QVector<UnifiedProfile> all = allUnifiedProfilesInternal();
    for (const GameProfileAssignment &g : m_settings.gameAssignments) {
        if (!g.enabled)
            continue;
        QVariantMap app;
        app[QStringLiteral("name")] = application;
        app[QStringLiteral("process")] = application;
        app[QStringLiteral("app_id")] = application;
        if (!assignmentMatches(g, app))
            continue;
        QVariantMap m = unifiedProfileInfo(g.profileId);
        if (m.isEmpty())
            continue;
        m[QStringLiteral("assignment_id")] = g.id;
        m[QStringLiteral("match_type")] = g.matchType;
        m[QStringLiteral("pattern")] = g.pattern;
        m[QStringLiteral("auto_start_recording")] = g.autoStartRecording;
        m[QStringLiteral("auto_start_streaming")] = g.autoStartStreaming;
        return m;
    }
    return {};
}

void AppController::refreshRunningApplications(bool force)
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (!force && now - m_lastGameScanMs < 500)
        return;
    m_lastGameScanMs = now;
    QVector<QVariantMap> apps;
    auto addApp = [&apps](const QVariantMap &row) {
        const QString pidKey = row.value(QStringLiteral("pid")).toDouble() > 0
                                   ? QStringLiteral("pid:%1").arg(qint64(row.value(QStringLiteral("pid")).toDouble()))
                                   : QString();
        const QString nameKey = row.value(QStringLiteral("name")).toString().toLower()
                                + QLatin1Char('|') + row.value(QStringLiteral("process")).toString().toLower();
        for (QVariantMap &existing : apps) {
            const QString ePid = existing.value(QStringLiteral("pid")).toDouble() > 0
                                     ? QStringLiteral("pid:%1").arg(qint64(existing.value(QStringLiteral("pid")).toDouble()))
                                     : QString();
            const QString eName = existing.value(QStringLiteral("name")).toString().toLower()
                                  + QLatin1Char('|') + existing.value(QStringLiteral("process")).toString().toLower();
            if ((!pidKey.isEmpty() && pidKey == ePid) || (pidKey.isEmpty() && eName == nameKey)) {
                for (auto it = row.begin(); it != row.end(); ++it) {
                    if (!existing.contains(it.key()) || existing.value(it.key()).toString().isEmpty())
                        existing.insert(it.key(), it.value());
                }
                if (row.value(QStringLiteral("vr")).toBool())
                    existing[QStringLiteral("vr")] = true;
                if (row.value(QStringLiteral("kind")).toString() == QStringLiteral("vr"))
                    existing[QStringLiteral("kind")] = QStringLiteral("vr");
                return;
            }
        }
        apps.append(row);
    };

    bool usedTestState = false;
    QString testStatePath = qEnvironmentVariable("NEBULA_TEST_VR_STATE_FILE");
    if (!testStatePath.isEmpty()) {
        QFile f(testStatePath);
        if (f.open(QIODevice::ReadOnly)) {
            const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
            if (root.contains(QStringLiteral("running_apps"))) {
                usedTestState = true;
                for (const QJsonValue &v : root.value(QStringLiteral("running_apps")).toArray()) {
                    const QJsonObject o = v.toObject();
                    QVariantMap row;
                    row[QStringLiteral("name")] = o.value(QStringLiteral("name")).toString(o.value(QStringLiteral("process")).toString());
                    row[QStringLiteral("process")] = o.value(QStringLiteral("process")).toString(row.value(QStringLiteral("name")).toString());
                    row[QStringLiteral("exe")] = o.value(QStringLiteral("exe")).toString();
                    row[QStringLiteral("app_id")] = o.value(QStringLiteral("app_id")).toString(o.value(QStringLiteral("name")).toString());
                    row[QStringLiteral("pid")] = double(o.value(QStringLiteral("pid")).toInt());
                    row[QStringLiteral("vr")] = o.value(QStringLiteral("vr")).toBool();
                    row[QStringLiteral("kind")] = o.value(QStringLiteral("vr")).toBool() ? QStringLiteral("vr")
                                                                                        : QStringLiteral("process");
                    row[QStringLiteral("game")] = o.value(QStringLiteral("game")).toBool(o.value(QStringLiteral("is_game")).toBool());
                    if (row.value(QStringLiteral("name")).toString().trimmed().isEmpty())
                        continue;
                    addApp(row);
                }
            }
        }
    }
    if (!usedTestState) {
        const QMap<QString, QVariantMap> procApps = scanProcApplications();
        for (const QVariantMap &row : procApps)
            addApp(row);
    }
    // VR applications come from the runtime detector in both modes.
    const VrStatus &st = m_vrManager.status();
    for (const VrAppInfo &a : st.apps) {
        if (a.name.trimmed().isEmpty() && a.process.trimmed().isEmpty())
            continue;
        QVariantMap row;
        row[QStringLiteral("name")] = a.name.isEmpty() ? a.process : a.name;
        row[QStringLiteral("process")] = a.process.isEmpty() ? a.name : a.process;
        row[QStringLiteral("exe")] = a.exe;
        row[QStringLiteral("app_id")] = a.exe.isEmpty() ? a.process : a.exe;
        row[QStringLiteral("pid")] = double(a.pid);
        row[QStringLiteral("vr")] = true;
        row[QStringLiteral("kind")] = QStringLiteral("vr");
        row[QStringLiteral("game")] = true;
        addApp(row);
    }
    // PipeWire audio application streams add stable application identifiers.
    for (const AudioNodeInfo &n : m_audio.apps()) {
        if (n.appName.trimmed().isEmpty() && n.processId <= 0)
            continue;
        QVariantMap row;
        row[QStringLiteral("name")] = n.appName.trimmed().isEmpty()
                                           ? (n.label.isEmpty() ? n.nodeName : n.label)
                                           : n.appName;
        row[QStringLiteral("process")] = QString();
        row[QStringLiteral("exe")] = n.appId;
        row[QStringLiteral("app_id")] = n.appId.isEmpty() ? n.appName : n.appId;
        row[QStringLiteral("pid")] = double(n.processId);
        row[QStringLiteral("vr")] = false;
        row[QStringLiteral("kind")] = QStringLiteral("audio");
        row[QStringLiteral("game")] = false;
        addApp(row);
    }

    QVector<QVariantMap> games;
    for (QVariantMap &row : apps) {
        const QString exe = row.value(QStringLiteral("exe")).toString();
        const QString lowerExe = exe.toLower();
        bool matched = row.value(QStringLiteral("game")).toBool()
                       || row.value(QStringLiteral("vr")).toBool();
        bool assignmentMatched = false;
        for (const GameProfileAssignment &g : m_settings.gameAssignments) {
            if (assignmentMatches(g, row)) {
                assignmentMatched = true;
                break;
            }
        }
        if (assignmentMatched)
            matched = true;
        if (!matched) {
            static const QStringList hints{
                QStringLiteral("/steamapps/"), QStringLiteral("/compatdata/"),
                QStringLiteral("/.local/share/Steam/"), QStringLiteral("/.wine/"),
                QStringLiteral("robloxplayer"), QStringLiteral("steam_app_"),
                QStringLiteral("gamescope"), QStringLiteral("proton")};
            for (const QString &h : hints) {
                if (lowerExe.contains(h) || row.value(QStringLiteral("process")).toString().toLower().contains(h)) {
                    matched = true;
                    break;
                }
            }
            if (lowerExe.endsWith(QStringLiteral(".exe")))
                matched = true;
        }
        row[QStringLiteral("game")] = matched;
        if (matched)
            games.append(row);
    }
    std::sort(apps.begin(), apps.end(), [](const QVariantMap &a, const QVariantMap &b) {
        return a.value(QStringLiteral("name")).toString().compare(
                   b.value(QStringLiteral("name")).toString(), Qt::CaseInsensitive) < 0;
    });
    std::sort(games.begin(), games.end(), [](const QVariantMap &a, const QVariantMap &b) {
        return a.value(QStringLiteral("name")).toString().compare(
                   b.value(QStringLiteral("name")).toString(), Qt::CaseInsensitive) < 0;
    });
    const bool changed = apps.size() != m_runningApplications.size()
                         || games.size() != m_detectedGames.size();
    m_runningApplications = apps;
    m_detectedGames = games;
    if (changed)
        emit gamesChanged();
    // Evaluate automatic switching for the current match set.
    const GameProfileAssignment *best = nullptr;
    QStringList bestApps;
    for (const GameProfileAssignment &g : m_settings.gameAssignments) {
        if (!g.enabled)
            continue;
        QStringList matchedNames;
        for (const QVariantMap &app : m_detectedGames) {
            if (assignmentMatches(g, app)) {
                const QString n = app.value(QStringLiteral("name")).toString();
                if (!matchedNames.contains(n))
                    matchedNames << n;
            }
        }
        if (matchedNames.isEmpty())
            continue;
        if (!best || g.priority > best->priority) {
            best = &g;
            bestApps = matchedNames;
        }
    }
    const QString newSignature = best
        ? QStringLiteral("%1|%2|%3").arg(best->id, best->profileId, bestApps.join(QLatin1Char(',')))
        : QString();
    if (newSignature != m_activeGameSignature) {
        const QString oldAssignment = m_activeGameSignature.section(QLatin1Char('|'), 0, 0);
        const QString newAssignment = newSignature.section(QLatin1Char('|'), 0, 0);
        // Multiple instances of the same game keep the same assignment and
        // must not reset or stop outputs started for that game. A switch to a
        // different assignment (or closing the game) stops only outputs that
        // Nebula started automatically.
        if (!m_activeGameSignature.isEmpty() && oldAssignment != newAssignment) {
            stopAutoStartedOutputsForGame();
            m_autoStartedRecording = false;
            m_autoStartedStreaming = false;
        }
        m_activeGameSignature = newSignature;
        m_manualOverrideSignature.clear();
    }
    if (!m_settings.autoProfileSwitching) {
        m_activeGameName = best ? bestApps.join(QStringLiteral(", ")) : QString();
        return;
    }
    if (!best) {
        // Stop outputs that Nebula started automatically for the game even if
        // the assigned profile was already active before the game launched.
        stopAutoStartedOutputsForGame();
        if (!m_autoProfileId.isEmpty()) {
            const QString restore = !m_previousProfileId.isEmpty() ? m_previousProfileId
                                                                  : m_settings.defaultProfileId;
            const QString oldAuto = m_autoProfileId;
            m_autoProfileId.clear();
            m_activeGameName.clear();
            bool restored = false;
            if (!restore.isEmpty() && restore != m_settings.activeProfileId
                && !unifiedProfileInfo(restore).isEmpty()) {
                QString err;
                const bool outputsBusy = isRecording() || isStreaming() || m_pendingRecord
                                         || m_pendingStream || isBusy();
                if (!outputsBusy && activateUnifiedProfile(restore, &err, false)) {
                    restored = true;
                    showMessage(QStringLiteral("Game closed. Restored profile: %1")
                                    .arg(activeProfileName()), QStringLiteral("info"));
                } else if (outputsBusy || err.startsWith(QStringLiteral("Stop "))) {
                    // Outputs are still stopping: remember that the pending target is a
                    // restore and keep m_previousProfileId until it is applied.
                    m_pendingProfileId = restore;
                    m_pendingProfileIsRestore = true;
                    logInfo(QStringLiteral("profiles"),
                            QStringLiteral("restore of profile '%1' deferred until outputs stop").arg(restore));
                } else if (!err.isEmpty()) {
                    logWarn(QStringLiteral("profiles"), err);
                }
            }
            if (restored || m_pendingProfileId.isEmpty() || !m_pendingProfileIsRestore)
                m_previousProfileId.clear();
            logInfo(QStringLiteral("profiles"),
                    QStringLiteral("game closed; left automatically selected profile %1").arg(oldAuto));
            emit gamesChanged();
        } else {
            // The game closed while a game switch was deferred. Cancel that
            // pending switch so stopping the output keeps the current profile.
            m_pendingProfileId.clear();
            m_pendingProfileIsRestore = false;
            m_activeGameName.clear();
            m_previousProfileId.clear();
        }
        return;
    }
    const QString appLabel = bestApps.join(QStringLiteral(", "));
    m_activeGameName = appLabel;
    const QVariantMap targetInfo = unifiedProfileInfo(best->profileId);
    if (targetInfo.isEmpty()) {
        logWarn(QStringLiteral("profiles"),
                QStringLiteral("assignment for '%1' points to missing profile %2").arg(appLabel, best->profileId));
        emit gamesChanged();
        return;
    }
    if (!m_manualOverrideSignature.isEmpty() && m_manualOverrideSignature == m_activeGameSignature) {
        emit gamesChanged();
        return;
    }
    const QString targetId = targetInfo.value(QStringLiteral("id")).toString();
    const bool alreadyActive = m_settings.activeProfileId == targetId;
    if (alreadyActive && m_autoProfileId.isEmpty()) {
        // Track the automatic association so closing the game can restore the
        // previous state and stop outputs that were auto-started.
        m_autoProfileId = targetId;
        if (m_previousProfileId.isEmpty())
            m_previousProfileId = m_settings.activeProfileId;
    }
    if (!alreadyActive) {
        QString error;
        const bool outputsActive = isRecording() || isStreaming() || m_pendingRecord || m_pendingStream;
        if (outputsActive && profileSwitchWouldInterrupt(targetId, &error)) {
            if (m_pendingProfileId != targetId) {
                m_pendingProfileId = targetId;
                logInfo(QStringLiteral("profiles"),
                        QStringLiteral("automatic switch to '%1' deferred: %2").arg(targetInfo.value(QStringLiteral("name")).toString(), error));
                showMessage(QStringLiteral("Profile switch to %1 is waiting for recording/streaming to stop.")
                                .arg(targetInfo.value(QStringLiteral("name")).toString()),
                            QStringLiteral("info"));
            }
            emit gamesChanged();
            return;
        }
        if (!activateUnifiedProfile(targetId, &error, true)) {
            logWarn(QStringLiteral("profiles"), QStringLiteral("automatic profile switch failed: %1").arg(error));
            emit gamesChanged();
            return;
        }
        showMessage(QStringLiteral("Profile switched to %1 for %2")
                        .arg(targetInfo.value(QStringLiteral("name")).toString(), appLabel),
                    QStringLiteral("info"));
    }
    if (best->autoStartRecording && !isRecording() && !m_pendingRecord && !m_autoStartedRecording) {
        m_autoStartedRecording = true;
        startRecording();
    }
    if (best->autoStartStreaming && !isStreaming() && !m_pendingStream && !m_streamReconnecting
        && !m_autoStartedStreaming) {
        m_autoStartedStreaming = true;
        startStreaming();
    }
    emit gamesChanged();
}

void AppController::stopAutoStartedOutputsForGame()
{
    if (m_autoStartedRecording) {
        m_autoStartedRecording = false;
        if (isRecording() || m_pendingRecord)
            stopRecording();
    }
    if (m_autoStartedStreaming) {
        m_autoStartedStreaming = false;
        if (isStreaming() || m_streamReconnecting || m_pendingStream)
            stopStreaming();
    }
}

bool AppController::profileSwitchWouldInterrupt(const QString &targetId, QString *reason) const
{
    const QVector<UnifiedProfile> all = allUnifiedProfilesInternal();
    const UnifiedProfile *p = findUnifiedProfile(all, targetId);
    if (!p)
        return false;
    QStringList needs;
    const AppSettings &s = m_settings;
    if ((isRecording() || m_pendingRecord) && (p->hasRecording || p->type == QStringLiteral("vr"))) {
        if (!(p->recordingVideo == s.recordingVideo) || p->container != s.container
            || p->remuxToMp4 != s.remuxToMp4
            || (!p->recordingsDir.isEmpty() && p->recordingsDir != s.recordingsDir))
            needs << QStringLiteral("recording");
    }
    if (p->hasVr && (isRecording() || isStreaming() || m_pendingRecord || m_pendingStream)) {
        if (!(p->vrVideo == s.vr.video) || p->vrEnabled != s.vr.enabled
            || p->vrCaptureSource != s.vr.captureSourcePreference
            || p->vrPreferredRuntime != s.vr.preferredRuntime
            || p->vrRecordMirrorWhileStreaming != s.vr.recordMirrorWhileStreaming)
            needs << QStringLiteral("VR output");
    }
    if ((isStreaming() || m_pendingStream) && p->hasStreaming) {
        if (!(p->streamingVideo == s.streamingVideo)
            || (!p->stream.activeDestinationId.isEmpty()
                && p->stream.activeDestinationId != s.stream.activeDestinationId)
            || (p->stream.provider != s.stream.provider && p->stream.activeDestinationId.isEmpty()
                && !p->stream.serverUrl.isEmpty())
            || (!p->stream.serverUrl.isEmpty() && p->stream.serverUrl != s.stream.serverUrl))
            needs << QStringLiteral("streaming");
    }
    if (needs.isEmpty())
        return false;
    if (reason) {
        *reason = QStringLiteral("Stop %1 before switching profiles; the new profile changes settings that cannot change during an active session.")
                      .arg(needs.join(QStringLiteral(" and ")));
    }
    return true;
}

bool AppController::activateUnifiedProfile(const QString &idOrName, QString *error, bool automatic)
{
    const QVector<UnifiedProfile> all = allUnifiedProfilesInternal();
    const UnifiedProfile *found = findUnifiedProfile(all, idOrName);
    if (!found) {
        if (error) *error = QStringLiteral("Profile not found: %1").arg(idOrName);
        return false;
    }
    const UnifiedProfile p = *found;
    const bool outputsActive = isRecording() || isStreaming() || m_pendingRecord || m_pendingStream;
    if (outputsActive && profileSwitchWouldInterrupt(p.id, error))
        return false;
    AppSettings next = m_settings;
    if (p.hasRecording) {
        next.recordingVideo = p.recordingVideo;
        next.recordingAudio = p.recordingAudio;
        next.container = p.container;
        next.remuxToMp4 = p.remuxToMp4;
        if (!p.recordingsDir.isEmpty())
            next.recordingsDir = p.recordingsDir;
    }
    if (p.hasStreaming) {
        next.streamingVideo = p.streamingVideo;
        next.streamingAudio = p.streamingAudio;
        StreamSettings merged = next.stream;
        merged.autoReconnect = p.stream.autoReconnect;
        merged.reconnectMaxAttempts = p.stream.reconnectMaxAttempts;
        merged.reconnectInitialDelayMs = p.stream.reconnectInitialDelayMs;
        merged.reconnectMaxDelayMs = p.stream.reconnectMaxDelayMs;
        merged.autoBitrateMinKbps = p.stream.autoBitrateMinKbps;
        merged.autoBitrateMaxKbps = p.stream.autoBitrateMaxKbps;
        merged.previewEnabled = p.stream.previewEnabled;
        // Destination reference: keep the live destination and its key. If the
        // profile references a destination that exists in the live settings,
        // select it; otherwise add a keyless copy from the profile.
        if (!p.stream.activeDestinationId.isEmpty()) {
            const StreamDestination *live = findStreamDestination(merged, p.stream.activeDestinationId);
            if (!live) {
                if (const StreamDestination *srcDest = findStreamDestination(p.stream, p.stream.activeDestinationId)) {
                    StreamDestination copy = *srcDest;
                    // Profiles never carry URLs or keys. A known provider gets its
                    // default ingest URL; a custom destination must be configured
                    // again before streaming.
                    copy.streamKey.clear();
                    copy.serverUrl.clear();
                    if (copy.provider != StreamProvider::Custom) {
                        const QVector<StreamServer> servers = streamServers(copy.provider);
                        if (!servers.isEmpty())
                            copy.serverUrl = servers.first().url;
                    }
                    merged.destinations.append(copy);
                }
            }
            if (findStreamDestination(merged, p.stream.activeDestinationId))
                merged.activeDestinationId = p.stream.activeDestinationId;
        } else if (p.stream.provider != merged.provider) {
            // A built-in streaming profile without a destination ID selects the
            // first live destination of its provider, if one exists.
            for (const StreamDestination &d : merged.destinations) {
                if (d.provider == p.stream.provider) {
                    merged.activeDestinationId = d.id;
                    break;
                }
            }
        }
        syncStreamFromActive(merged);
        next.stream = merged;
    }
    if (p.hasVr) {
        next.vr.enabled = p.vrEnabled;
        next.vr.video = p.vrVideo;
        next.vr.preferredRuntime = p.vrPreferredRuntime;
        next.vr.captureSourcePreference = p.vrCaptureSource;
        if (!p.vrMirrorSource.isEmpty())
            next.vr.mirror.label = p.vrMirrorSource;
        next.vr.recordMirrorWhileStreaming = p.vrRecordMirrorWhileStreaming;
        next.vr.gameAudioRecording = p.vrGameAudioRecording;
        next.vr.gameAudioStreaming = p.vrGameAudioStreaming;
        next.vr.headsetMicRecording = p.vrHeadsetMicRecording;
        next.vr.headsetMicStreaming = p.vrHeadsetMicStreaming;
        next.vr.virtualSpeakerRecording = p.vrVirtualSpeakerRecording;
        next.vr.virtualSpeakerStreaming = p.vrVirtualSpeakerStreaming;
        if (p.type == QStringLiteral("vr")) {
            // VR profiles include the recording configuration for the mirror.
            if (p.hasRecording) {
                // The recording block above already applied these fields.
            } else {
                next.recordingVideo = p.recordingVideo;
                next.recordingAudio = p.recordingAudio;
                next.container = p.container;
                next.remuxToMp4 = p.remuxToMp4;
                if (!p.recordingsDir.isEmpty())
                    next.recordingsDir = p.recordingsDir;
            }
            next.streamingAudio = p.streamingAudio;
        }
    }
    const QString previous = m_settings.activeProfileId;
    next.activeProfileId = p.id;
    if (!p.builtin) {
        for (UnifiedProfile &u : next.unifiedProfiles) {
            if (u.id == p.id) {
                u.lastUsedAt = QDateTime::currentDateTimeUtc();
                break;
            }
        }
    }
    m_profileLastUsed[p.id] = QDateTime::currentDateTimeUtc();
    if (automatic) {
        if (m_autoProfileId.isEmpty() && previous != p.id)
            m_previousProfileId = previous;
        m_autoProfileId = p.id;
    } else {
        // A manual switch cancels any deferred automatic switch or restore so it
        // cannot unexpectedly apply after outputs stop.
        m_pendingProfileId.clear();
        m_pendingProfileIsRestore = false;
        if (!m_activeGameSignature.isEmpty())
            m_manualOverrideSignature = m_activeGameSignature;
    }
    applySettings(next);
    emit profilesChanged();
    logInfo(QStringLiteral("profiles"),
            QStringLiteral("activated profile '%1' (%2)").arg(p.name, p.id));
    return true;
}

void AppController::applyPendingProfileIfIdle()
{
    if (m_pendingProfileId.isEmpty())
        return;
    if (isRecording() || isStreaming() || m_pendingRecord || m_pendingStream || isBusy())
        return;
    const QString target = m_pendingProfileId;
    const bool pendingRestore = m_pendingProfileIsRestore;
    m_pendingProfileId.clear();
    m_pendingProfileIsRestore = false;
    if (pendingRestore) {
        const QString back = !m_previousProfileId.isEmpty() ? m_previousProfileId : target;
        QString err;
        m_autoProfileId.clear();
        m_previousProfileId.clear();
        if (!back.isEmpty() && back != m_settings.activeProfileId && !unifiedProfileInfo(back).isEmpty()) {
            if (activateUnifiedProfile(back, &err, false))
                showMessage(QStringLiteral("Restored profile: %1").arg(activeProfileName()),
                            QStringLiteral("info"));
            else
                logWarn(QStringLiteral("profiles"), QStringLiteral("pending profile restore failed: %1").arg(err));
        }
        return;
    }
    // Apply a pending automatic game switch only while the game is still
    // running. A game that closed before outputs stopped is cancelled.
    bool gameStillRunning = false;
    for (const GameProfileAssignment &g : m_settings.gameAssignments) {
        if (g.profileId != target || !g.enabled)
            continue;
        for (const QVariantMap &app : m_detectedGames) {
            if (assignmentMatches(g, app))
                gameStillRunning = true;
        }
    }
    const bool restore = !m_autoProfileId.isEmpty() && target == m_previousProfileId;
    if (!gameStillRunning && !restore) {
        // The game closed before outputs stopped. Restore the profile that was
        // active before automatic switching; with no automatic profile just
        // keep the current profile.
        if (!m_autoProfileId.isEmpty()) {
            const QString back = !m_previousProfileId.isEmpty() ? m_previousProfileId
                                                               : m_settings.defaultProfileId;
            m_autoProfileId.clear();
            if (!back.isEmpty() && back != m_settings.activeProfileId && !unifiedProfileInfo(back).isEmpty()) {
                QString err;
                if (!activateUnifiedProfile(back, &err, false))
                    logWarn(QStringLiteral("profiles"), err);
            }
        }
        m_previousProfileId.clear();
        return;
    }
    QString err;
    if (!activateUnifiedProfile(target, &err, true))
        logWarn(QStringLiteral("profiles"), QStringLiteral("pending profile switch failed: %1").arg(err));
    else
        showMessage(QStringLiteral("Applied pending profile: %1").arg(activeProfileName()),
                    QStringLiteral("info"));
}

bool AppController::createProfileFromCurrent(const QString &name, const QString &type,
                                              const QString &category, const QString &note)
{
    QString error;
    if (!createUnifiedProfile(name, type, category, note, QString(), &error)) {
        showMessage(error, QStringLiteral("error"));
        return false;
    }
    showMessage(QStringLiteral("Profile saved: %1").arg(name), QStringLiteral("success"));
    return true;
}

bool AppController::updateProfileDetails(const QString &idOrName, const QString &newName,
                                         const QString &category, const QString &note)
{
    QString error;
    QVariantMap patch;
    patch[QStringLiteral("name")] = newName;
    patch[QStringLiteral("category")] = category;
    patch[QStringLiteral("note")] = note;
    if (!updateUnifiedProfile(idOrName, patch, &error)) {
        showMessage(error, QStringLiteral("error"));
        return false;
    }
    showMessage(QStringLiteral("Profile details saved."), QStringLiteral("success"));
    return true;
}

bool AppController::updateProfileFromCurrent(const QString &idOrName)
{
    QString error;
    QVariantMap patch;
    patch[QStringLiteral("from_current")] = true;
    if (!updateUnifiedProfile(idOrName, patch, &error)) {
        showMessage(error, QStringLiteral("error"));
        return false;
    }
    showMessage(QStringLiteral("Profile updated from the current settings."), QStringLiteral("success"));
    return true;
}

bool AppController::applyUnifiedProfile(const QString &idOrName)
{
    QString error;
    if (!activateUnifiedProfile(idOrName, &error, false)) {
        showMessage(error, QStringLiteral("error"));
        return false;
    }
    showMessage(QStringLiteral("Profile applied: %1").arg(activeProfileName()), QStringLiteral("success"));
    return true;
}

bool AppController::duplicateProfileById(const QString &idOrName, const QString &newName)
{
    QString error;
    if (!duplicateUnifiedProfile(idOrName, newName, &error)) {
        showMessage(error, QStringLiteral("error"));
        return false;
    }
    showMessage(QStringLiteral("Profile duplicated as %1").arg(newName), QStringLiteral("success"));
    return true;
}

bool AppController::deleteProfileById(const QString &idOrName)
{
    QString error;
    if (!deleteUnifiedProfile(idOrName, &error)) {
        showMessage(error, QStringLiteral("error"));
        return false;
    }
    showMessage(QStringLiteral("Profile deleted."), QStringLiteral("success"));
    return true;
}

bool AppController::renameProfileById(const QString &idOrName, const QString &newName)
{
    QString error;
    if (!renameUnifiedProfile(idOrName, newName, &error)) {
        showMessage(error, QStringLiteral("error"));
        return false;
    }
    showMessage(QStringLiteral("Profile renamed to %1").arg(newName), QStringLiteral("success"));
    return true;
}

bool AppController::setDefaultProfileById(const QString &idOrName)
{
    QString error;
    if (!setDefaultUnifiedProfile(idOrName, &error)) {
        showMessage(error, QStringLiteral("error"));
        return false;
    }
    const QVariantMap info = unifiedProfileInfo(idOrName);
    showMessage(QStringLiteral("Default profile set: %1")
                    .arg(info.value(QStringLiteral("name")).toString()), QStringLiteral("success"));
    return true;
}

QString AppController::exportProfileJsonText(const QString &idOrName)
{
    QString error;
    const QString text = exportUnifiedProfileJson(idOrName, &error);
    if (!error.isEmpty()) {
        showMessage(error, QStringLiteral("error"));
        return {};
    }
    showMessage(QStringLiteral("Profile exported. It contains no stream keys."), QStringLiteral("success"));
    return text;
}

bool AppController::importProfileJsonText(const QString &json, bool overwrite)
{
    QString error;
    bool replaced = false;
    if (!importUnifiedProfileJson(json, overwrite, nullptr, &replaced, &error)) {
        showMessage(error, QStringLiteral("error"));
        return false;
    }
    showMessage(replaced ? QStringLiteral("Existing profile replaced. Stream keys are never imported.")
                         : QStringLiteral("Profile imported. Stream keys are never imported."),
                QStringLiteral("success"));
    return true;
}

bool AppController::assignProfileToGame(const QString &profileId, const QString &application,
                                        const QString &matchType, const QString &pattern,
                                        bool autoStartRecording, bool autoStartStreaming)
{
    QString error;
    if (!assignProfileToApplication(profileId, application, matchType, pattern,
                                    autoStartRecording, autoStartStreaming, 0, &error)) {
        showMessage(error, QStringLiteral("error"));
        return false;
    }
    showMessage(QStringLiteral("Profile assigned to %1").arg(application.trimmed().isEmpty() ? pattern : application),
                QStringLiteral("success"));
    return true;
}

bool AppController::removeProfileAssignmentById(const QString &id)
{
    QString error;
    if (!removeGameProfileAssignment(id, &error)) {
        showMessage(error, QStringLiteral("error"));
        return false;
    }
    showMessage(QStringLiteral("Game profile assignment removed."), QStringLiteral("success"));
    return true;
}

void AppController::setAutoSwitchEnabled(bool enabled)
{
    setAutoProfileSwitchingEnabled(enabled);
    showMessage(enabled ? QStringLiteral("Automatic profile switching is on.")
                        : QStringLiteral("Automatic profile switching is off."),
                QStringLiteral("info"));
}

void AppController::refreshDetectedGames()
{
    refreshRunningApplications(true);
    showMessage(QStringLiteral("Detected %1 running application(s) and %2 game(s).")
                    .arg(m_runningApplications.size()).arg(m_detectedGames.size()),
                QStringLiteral("info"));
}

void AppController::setOverlayElementVisible(const QString &element, bool visible)
{
    AppSettings next = m_settings;
    if (element == QStringLiteral("replay")) next.overlay.showReplay = visible;
    else if (element == QStringLiteral("recording")) next.overlay.showRecording = visible;
    else if (element == QStringLiteral("streaming")) next.overlay.showStreaming = visible;
    else if (element == QStringLiteral("vr")) next.overlay.showVr = visible;
    else if (element == QStringLiteral("performance")) next.overlay.showPerformance = visible;
    else if (element == QStringLiteral("quick_actions")) next.overlay.showQuickActions = visible;
    else if (element == QStringLiteral("profile_selector")) next.overlay.showProfileSelector = visible;
    else if (element == QStringLiteral("screenshot")) next.overlay.showScreenshot = visible;
    else return;
    applySettings(next);
    emit overlayChanged();
}

void AppController::setOverlayScale(int percent)
{
    AppSettings next = m_settings;
    next.overlay.overlayScale = std::clamp(percent, 80, 125);
    applySettings(next);
    emit overlayChanged();
}

bool AppController::resetSettings(const QString &sectionIn)
{
    const QString section = sectionIn.trimmed().toLower();
    const AppSettings d = AppSettings::defaults();
    AppSettings next = m_settings;
    bool known = true;
    if (section.isEmpty() || section == QStringLiteral("all")) {
        if (isRecording() || isStreaming()) {
            showMessage(QStringLiteral("Stop recording and streaming before resetting all settings."), QStringLiteral("error"));
            return false;
        }
        // Reset everything to safe defaults but keep existing streaming
        // credentials/destinations separate from ordinary settings. Keep the
        // current recordings folder too: resetting must never widen the
        // recording/delete scope by silently changing the directory.
        const StreamSettings credentials = m_settings.stream;
        const QString keepRecordingsDir = m_settings.recordingsDir;
        next = d;
        if (!keepRecordingsDir.isEmpty())
            next.recordingsDir = keepRecordingsDir;
        next.stream.destinations = credentials.destinations;
        next.stream.streamKey = credentials.streamKey;
        next.stream.activeDestinationId = credentials.activeDestinationId;
        next.stream.provider = credentials.provider;
        next.stream.serverUrl = credentials.serverUrl;
        next.legacyProfilesMigrated = true;
        next.unifiedProfiles.clear();
        next.gameAssignments.clear();
        next.activeProfileId.clear();
        next.defaultProfileId = d.defaultProfileId;
        next.benchmarkResults.clear();
        next.optimization = d.optimization;
    } else if (section == QStringLiteral("recording") || section == QStringLiteral("recording_video")) {
        next.recordingVideo = d.recordingVideo;
        next.recordingSource = d.recordingSource;
        next.container = d.container;
        next.remuxToMp4 = d.remuxToMp4;
        next.filenameTemplate = d.filenameTemplate;
        next.dateFormat = d.dateFormat;
        next.timeFormat = d.timeFormat;
    } else if (section == QStringLiteral("recording_audio")) {
        next.recordingAudio = d.recordingAudio;
    } else if (section == QStringLiteral("streaming") || section == QStringLiteral("streaming_video")) {
        next.streamingVideo = d.streamingVideo;
        next.stream.autoReconnect = d.stream.autoReconnect;
        next.stream.reconnectMaxAttempts = d.stream.reconnectMaxAttempts;
        next.stream.reconnectInitialDelayMs = d.stream.reconnectInitialDelayMs;
        next.stream.reconnectMaxDelayMs = d.stream.reconnectMaxDelayMs;
        next.stream.autoBitrateMinKbps = d.stream.autoBitrateMinKbps;
        next.stream.autoBitrateMaxKbps = d.stream.autoBitrateMaxKbps;
        next.stream.previewEnabled = d.stream.previewEnabled;
    } else if (section == QStringLiteral("streaming_audio")) {
        next.streamingAudio = d.streamingAudio;
    } else if (section == QStringLiteral("audio")) {
        next.recordingAudio = d.recordingAudio;
        next.streamingAudio = d.streamingAudio;
    } else if (section == QStringLiteral("vr")) {
        const QString mirror = m_settings.vr.mirror.label;
        next.vr = d.vr;
        next.vr.mirror.label = mirror;
        next.vr.sourceConfigured = m_settings.vr.sourceConfigured;
    } else if (section == QStringLiteral("overlay")) {
        next.overlay = d.overlay;
    } else if (section == QStringLiteral("optimization")) {
        next.optimization = d.optimization;
    } else if (section == QStringLiteral("general")) {
        next.showTrayIcon = d.showTrayIcon;
        next.limitPreviewFps = d.limitPreviewFps;
        next.keyframeWhenStreaming = d.keyframeWhenStreaming;
        next.lowSpaceWarningGb = d.lowSpaceWarningGb;
        next.autoCleanup = d.autoCleanup;
        next.cleanupKeepDays = d.cleanupKeepDays;
    } else if (section == QStringLiteral("profiles")) {
        next.unifiedProfiles.clear();
        next.gameAssignments.clear();
        next.activeProfileId.clear();
        next.defaultProfileId = d.defaultProfileId;
        next.autoProfileSwitching = d.autoProfileSwitching;
    } else {
        known = false;
    }
    if (!known) {
        showMessage(QStringLiteral("Unknown settings section: %1").arg(section), QStringLiteral("error"));
        return false;
    }
    applySettings(next);
    emit overlayChanged();
    emit optimizationChanged();
    emit profilesChanged();
    showMessage(section.isEmpty() || section == QStringLiteral("all")
                    ? QStringLiteral("All settings were reset to safe defaults. Streaming destinations and keys were kept separate.")
                    : QStringLiteral("Settings reset: %1").arg(section),
                QStringLiteral("success"));
    return true;
}

bool AppController::importLegacyProfileSettings(const AppSettings &legacy, const QString &nameIn,
                                                const QString &description, bool overwrite,
                                                QString *importedId, bool *replaced, QString *error)
{
    if (replaced) *replaced = false;
    const QString name = nameIn.trimmed();
    if (name.isEmpty()) {
        if (error) *error = QStringLiteral("A profile name is required.");
        return false;
    }
    if (!legacy.isValid()) {
        if (error) *error = QStringLiteral("The imported profile is not valid.");
        return false;
    }
    if (!isSafeProfileRecordingsDir(legacy.recordingsDir)) {
        if (error) *error = QStringLiteral("The profile has an unsafe recordings folder.");
        return false;
    }
    const QVector<UnifiedProfile> all = allUnifiedProfilesInternal();
    for (const UnifiedProfile &q : all) {
        if (q.builtin && q.name.compare(name, Qt::CaseInsensitive) == 0) {
            if (error) *error = QStringLiteral("That name belongs to a built-in profile.");
            return false;
        }
    }
    int existing = -1;
    for (int i = 0; i < m_settings.unifiedProfiles.size(); ++i) {
        if (m_settings.unifiedProfiles.at(i).name.compare(name, Qt::CaseInsensitive) == 0) {
            existing = i;
            break;
        }
    }
    if (existing >= 0 && !overwrite) {
        if (error) *error = QStringLiteral("A profile named '%1' already exists.").arg(name);
        return false;
    }
    UnifiedProfile p;
    QString base = cleanProfileId(name);
    p.id = base;
    int n = 2;
    while (findUnifiedProfile(all, p.id) != nullptr) p.id = base + QStringLiteral("-%1").arg(n++);
    p.name = name;
    p.note = description.trimmed();
    p.category = QStringLiteral("Imported");
    p.type = QStringLiteral("combined");
    p.builtin = false;
    p.createdAt = QDateTime::currentDateTimeUtc();
    p.hasRecording = true;
    p.recordingsDir = legacy.recordingsDir;
    p.container = legacy.container;
    p.remuxToMp4 = legacy.remuxToMp4;
    p.recordingVideo = legacy.recordingVideo;
    p.recordingAudio = legacy.recordingAudio;
    p.hasStreaming = true;
    p.streamingVideo = legacy.streamingVideo;
    p.streamingAudio = legacy.streamingAudio;
    p.stream = legacy.stream;
    p.stream.streamKey.clear();
    p.stream.serverUrl.clear();
    for (StreamDestination &d : p.stream.destinations) {
        d.streamKey.clear();
        d.serverUrl.clear();
    }
    p.hasVr = legacy.vr.enabled;
    p.vrEnabled = legacy.vr.enabled;
    p.vrPreferredRuntime = legacy.vr.preferredRuntime;
    p.vrCaptureSource = legacy.vr.captureSourcePreference;
    p.vrMirrorSource = legacy.vr.mirror.label;
    p.vrRecordMirrorWhileStreaming = legacy.vr.recordMirrorWhileStreaming;
    p.vrVideo = legacy.vr.video;
    p.vrGameAudioRecording = legacy.vr.gameAudioRecording;
    p.vrGameAudioStreaming = legacy.vr.gameAudioStreaming;
    p.vrHeadsetMicRecording = legacy.vr.headsetMicRecording;
    p.vrHeadsetMicStreaming = legacy.vr.headsetMicStreaming;
    p.vrVirtualSpeakerRecording = legacy.vr.virtualSpeakerRecording;
    p.vrVirtualSpeakerStreaming = legacy.vr.virtualSpeakerStreaming;
    AppSettings next = m_settings;
    if (existing >= 0) {
        p.id = next.unifiedProfiles.at(existing).id;
        p.createdAt = next.unifiedProfiles.at(existing).createdAt;
        next.unifiedProfiles[existing] = p;
        if (replaced) *replaced = true;
    } else {
        next.unifiedProfiles.append(p);
    }
    applySettings(next);
    emit profilesChanged();
    if (importedId) *importedId = p.id;
    return true;
}

void AppController::migrateLegacyProfiles()
{
    if (m_settings.legacyProfilesMigrated)
        return;
    m_settings.legacyProfilesMigrated = true;
    QFile f(QDir(configDir()).filePath(QStringLiteral("profiles.json")));
    if (f.open(QIODevice::ReadOnly)) {
        const QJsonObject store = QJsonDocument::fromJson(f.readAll()).object();
        const QJsonArray legacyProfiles = store.value(QStringLiteral("profiles")).toArray();
        const QString legacyActive = store.value(QStringLiteral("active_profile")).toString();
        for (const QJsonValue &v : legacyProfiles) {
            const QJsonObject entry = v.toObject();
            const QString name = entry.value(QStringLiteral("name")).toString().trimmed();
            QJsonObject stored = entry.value(QStringLiteral("settings")).toObject();
            if (name.isEmpty() || stored.isEmpty())
                continue;
            bool nameExists = false;
            for (const UnifiedProfile &p : allUnifiedProfilesInternal()) {
                if (p.name.compare(name, Qt::CaseInsensitive) == 0) {
                    nameExists = true;
                    break;
                }
            }
            if (nameExists)
                continue;
            const AppSettings legacy = AppSettings::fromJson(stored);
            UnifiedProfile p;
            p.id = cleanProfileId(name);
            int n = 2;
            while (findUnifiedProfile(m_settings.unifiedProfiles, p.id) != nullptr
                   || findUnifiedProfile(allUnifiedProfilesInternal(), p.id) != nullptr)
                p.id = cleanProfileId(name) + QStringLiteral("-%1").arg(n++);
            p.name = name;
            p.note = entry.value(QStringLiteral("description")).toString().trimmed();
            p.category = QStringLiteral("Migrated");
            p.type = QStringLiteral("combined");
            p.builtin = false;
            p.createdAt = QDateTime::currentDateTimeUtc();
            p.hasRecording = true;
            p.recordingsDir = legacy.recordingsDir;
            p.container = legacy.container;
            p.remuxToMp4 = legacy.remuxToMp4;
            p.recordingVideo = legacy.recordingVideo;
            p.recordingAudio = legacy.recordingAudio;
            p.hasStreaming = true;
            p.streamingVideo = legacy.streamingVideo;
            p.streamingAudio = legacy.streamingAudio;
            p.stream = legacy.stream;
            p.stream.streamKey.clear();
            for (StreamDestination &d : p.stream.destinations)
                d.streamKey.clear();
            p.hasVr = legacy.vr.enabled;
            p.vrEnabled = legacy.vr.enabled;
            p.vrPreferredRuntime = legacy.vr.preferredRuntime;
            p.vrCaptureSource = legacy.vr.captureSourcePreference;
            p.vrMirrorSource = legacy.vr.mirror.label;
            p.vrRecordMirrorWhileStreaming = legacy.vr.recordMirrorWhileStreaming;
            p.vrVideo = legacy.vr.video;
            p.vrGameAudioRecording = legacy.vr.gameAudioRecording;
            p.vrGameAudioStreaming = legacy.vr.gameAudioStreaming;
            p.vrHeadsetMicRecording = legacy.vr.headsetMicRecording;
            p.vrHeadsetMicStreaming = legacy.vr.headsetMicStreaming;
            p.vrVirtualSpeakerRecording = legacy.vr.virtualSpeakerRecording;
            p.vrVirtualSpeakerStreaming = legacy.vr.virtualSpeakerStreaming;
            m_settings.unifiedProfiles.append(p);
            if (legacyActive.compare(name, Qt::CaseInsensitive) == 0)
                m_settings.activeProfileId = p.id;
            logInfo(QStringLiteral("profiles"),
                    QStringLiteral("migrated legacy profile '%1' to unified profile %2").arg(name, p.id));
        }
    }
    m_settings.sanitize();
    m_store.setSettings(m_settings);
    m_store.save();
}

} // namespace nb
