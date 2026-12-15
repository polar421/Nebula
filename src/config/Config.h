// SPDX-License-Identifier: GPL-3.0-or-later
// Nebula - settings model. All values are plain data so they can be serialised,
// copied between threads and unit tested without Qt GUI.
#pragma once

#include <QDateTime>
#include <QJsonObject>
#include <QMap>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

namespace nb {

enum class Codec { H264 = 0, HEVC = 1 };
// Quality and Auto are used by streaming too. Cbr and Vbr are recording rate
// control modes; Manual stays as the old name for a variable target.
enum class BitrateMode { Quality = 0, Auto = 1, Manual = 2, Cbr = 3, Vbr = 4 };
enum class QualityPreset { SmallFiles = 0, Balanced = 1, HighQuality = 2, Maximum = 3 };
enum class ColorRange { Limited = 0, Full = 1 };
enum class EncoderPreference { Auto = 0, Hardware = 1, Software = 2 };
enum class StreamProvider { YouTube = 0, Twitch = 1, Custom = 2 };
enum class CaptureKind { Desktop = 0, Window = 1, PipeWireNode = 2, VrMirror = 3, TestPattern = 4 };

struct VideoSettings {
    int width = 1920;
    int height = 1080;
    int fps = 60;
    Codec codec = Codec::H264;
    bool tenBit = false;
    ColorRange range = ColorRange::Limited;
    bool recordCursor = true;
    BitrateMode mode = BitrateMode::Quality;
    QualityPreset quality = QualityPreset::Balanced;
    int bitrateKbps = 12000;
    int minBitrateKbps = 0; // 0 = derive from target
    int maxBitrateKbps = 0;
    EncoderPreference encoder = EncoderPreference::Auto;
    int keyframeSeconds = 2;
    int maxFileSizeMb = 0; // 0 = no cap, >=512 rotates the file
    // Empty means "derive from the bit depth". Only formats the encoder can
    // open are accepted: yuv420p or p010le on hardware, yuv420p10le on CPU.
    QString colorFormat;
    QString scaling = QStringLiteral("bilinear"); // nearest, bilinear, bicubic, lanczos
    // Empty means the preset from the quality level. NVENC p1..p7 or an x264
    // preset name. Applied only when it matches the chosen encoder.
    QString encoderPreset;
    // Extra encoder options as key=value pairs separated by ';'. Only a small
    // allow-list of safe picture options is kept.
    QString customOptions;
    // Source crop in percent of each edge (0 means off). The crop is applied
    // before scaling and does not change the output resolution.
    int cropLeft = 0;
    int cropTop = 0;
    int cropRight = 0;
    int cropBottom = 0;
    // "source" keeps the source aspect; other values center-crop the source to
    // 16:9, 16:10, 4:3, 1:1 or 21:9 before scaling to the output size.
    QString aspectRatio = QStringLiteral("source");

    bool operator==(const VideoSettings &) const = default;
};

// A named video configuration. Built-in presets are fixed; a user can save a
// copy under a new name and edit that copy.
struct VideoPreset {
    QString id;
    QString name;
    VideoSettings video;
    bool builtin = false;
    QString note;

    bool operator==(const VideoPreset &) const = default;
};

QVector<VideoPreset> builtInVideoPresets();
// Output profiles for Phase 5 recording, named for the recording goal rather
// than the codec alone. They touch only recordingVideo when applied.
QVector<VideoPreset> builtInRecordingProfiles();

// Finds a preset by id first, then by name, in a custom list or the built-in
// list. Returns nullptr when nothing matches.
const VideoPreset *findVideoPreset(const QVector<VideoPreset> &custom, const QString &idOrName);

// How applications without an explicit selection are routed.
enum class AppRoutingMode {
    IncludeSelected = 0, // only explicitly included applications
    ExcludeSelected = 1, // every application except explicitly excluded ones
    CaptureAll = 2       // every application, regardless of selection flags
};

// A single audio channel the user can include in a mix.
struct AppSelection {
    QString appName;   // PipeWire application.name, e.g. "Roblox"
    QString nodeName;  // PipeWire node.name, unique per stream instance
    QString display;   // pretty label for the UI
    bool enabled = true;
    double volume = 1.0;
    // Stable metadata used for restoration across application restarts.
    QString appId;     // application.id / process binary fallback
    QString icon;      // icon name when PipeWire provides one
    int processId = 0; // diagnostics only, never used as the saved key
    bool muted = false;

    bool operator==(const AppSelection &) const = default;
};

struct TrackSelection {
    bool desktop = true;
    bool mic = true;
    bool apps = true;
    // Appended fields keep the old positional initialisers valid.
    QString name;          // empty uses "Track N"
    bool enabled = true;
    double volume = 1.0;
    bool muted = false;
    QStringList appNames;  // optional per-application assignments when apps is false

    bool operator==(const TrackSelection &) const = default;
};

struct AudioProfile {
    // Microphone
    bool micEnabled = true;
    QString micNode;       // node.name of Audio/Source
    QString micLabel;
    double micVolume = 1.0;

    // Desktop / game audio
    bool desktopEnabled = true;
    QString desktopSink;   // node.name of Audio/Sink
    double desktopVolume = 1.0;

    // Applications
    bool appsFollowDefault = true; // legacy alias; false selects IncludeSelected
    bool appsEnabled = true;       // master switch for the application bus
    double appsVolume = 1.0;
    QVector<AppSelection> apps;

    // Recording only: separate tracks
    int trackCount = 2;
    QVector<TrackSelection> tracks{{true, true, true}, {false, true, true}, {true, false, false}, {false, false, false}};

    // Independent bus mutes and microphone processing. Every field is stored
    // separately for recording and streaming.
    bool micMuted = false;
    bool micMonitor = false;
    double micMonitorVolume = 0.6;
    double micGainDb = 0.0;
    bool micNoiseSuppression = false;
    bool micNoiseGateEnabled = false;
    double micNoiseGateThresholdDb = -45.0;
    bool micCompressorEnabled = false;
    double micCompressorThresholdDb = -18.0;
    double micCompressorRatio = 3.0;
    QString micChannel = QStringLiteral("stereo"); // stereo, mono, left, right
    bool desktopMuted = false;
    bool appsMuted = false;
    AppRoutingMode appMode = AppRoutingMode::ExcludeSelected;

    // Output quality. AAC supports 44.1/48 kHz; Opus is 48 kHz only.
    QString audioCodec = QStringLiteral("aac"); // aac or opus
    int audioSampleRate = 48000;
    int audioChannels = 2;
    int audioBitrateKbps = 192;
    // Additional microphones mixed into the same microphone bus. VR headset
    // microphones use this so a desktop microphone can stay selected too.
    QStringList extraMics;

    bool operator==(const AudioProfile &) const = default;
};

struct SourceSettings {
    CaptureKind kind = CaptureKind::Desktop;
    QString restoreToken;   // portal restore token (monitor / window choice)
    QString label = QStringLiteral("Entire desktop");
    QString pipewireNode;   // for CaptureKind::PipeWireNode

    bool operator==(const SourceSettings &) const = default;
};

// A selectable ingestion server for a provider. The engine only sees the URLs;
// provider names never appear in the streaming pipeline itself.
struct StreamServer {
    QString name;
    QString url;
    bool hasKey = false;
    bool backup = false;
};

// A saved streaming destination. Keys are moved to the system keyring by
// SettingsStore where available; the in-memory model still carries them so the
// engine can use them without a keyring lookup at start time.
struct StreamDestination {
    QString id;
    QString name;
    StreamProvider provider = StreamProvider::YouTube;
    QString serverUrl;      // empty = provider default URL
    QString streamKey;
    bool supportsHevc = false; // opt-in; standard YouTube/Twitch RTMP do not

    bool operator==(const StreamDestination &) const = default;
};

struct StreamSettings {
    StreamProvider provider = StreamProvider::YouTube;
    QString serverUrl;      // custom RTMP/RTMPS url, empty = provider default
    QString streamKey;
    bool previewEnabled = true;
    bool autoReconnect = true;
    QVector<StreamDestination> destinations;
    QString activeDestinationId;
    int reconnectMaxAttempts = 5;
    int reconnectInitialDelayMs = 1000;
    int reconnectMaxDelayMs = 15000;
    int autoBitrateMinKbps = 1500;
    int autoBitrateMaxKbps = 0; // 0 = the destination maximum

    bool operator==(const StreamSettings &) const = default;
};

struct VrProfile {
    QString id;
    QString name;
    QString note;
    // Empty applies to the default VR session. A value matches a VR game by
    // application name, process name or executable name without registration.
    QString application;
    VideoSettings video;
    SourceSettings source;
    bool hasSource = false;
    QString captureMode = QStringLiteral("mirror");
    bool builtin = false;

    bool operator==(const VrProfile &) const = default;
};

QVector<VrProfile> builtInVrProfiles();
const VrProfile *findVrProfile(const QVector<VrProfile> &custom, const QString &idOrName);

struct VrSettings {
    bool enabled = false;
    bool autoSwitch = true;
    QString profileName = QStringLiteral("VR 1440p60 HEVC");
    // Unified profile preferences. "auto" means use the active OpenXR runtime.
    QString preferredRuntime = QStringLiteral("auto");
    // "auto", "mirror" or "test". Direct/stereo remain unavailable.
    QString captureSourcePreference = QStringLiteral("auto");
    SourceSettings mirror;         // which desktop mirror to capture
    VideoSettings video;           // VR recording profile
    bool recordMirrorWhileStreaming = true;
    QString preferredProcess = QStringLiteral("wivrn-server");

    // Capture mode. "mirror" is the supported desktop mirror path. "direct"
    // and "stereo" are reserved for direct OpenXR eye-buffer capture and stay
    // reported as unsupported until a runtime-compatible implementation exists.
    QString captureMode = QStringLiteral("mirror");
    QString activeProfileId = QStringLiteral("vr-1440p60-hevc");
    QVector<VrProfile> profiles;   // user VR profiles (built-ins are code)
    bool sourceConfigured = false; // user explicitly selected a VR source
    bool stopOnSessionEnd = true;
    bool autoRecoverCapture = true;
    QString windowId;              // KWin internal ID of the selected mirror
    QString windowClass;
    int windowPid = 0;
    int sourceWidth = 0;           // metadata reported by the mirror window
    int sourceHeight = 0;

    // VR audio routing, independent for recording and streaming.
    bool gameAudioRecording = true;
    bool gameAudioStreaming = true;
    bool headsetMicRecording = false;
    bool headsetMicStreaming = false;
    bool virtualSpeakerRecording = true;
    bool virtualSpeakerStreaming = true;

    bool operator==(const VrSettings &) const = default;
};

struct OverlaySettings {
    bool enabled = true;
    // Element visibility. The instant replay card already shows that it is
    // unavailable; hiding it keeps the overlay lighter.
    bool showReplay = true;
    bool showRecording = true;
    bool showStreaming = true;
    bool showVr = true;
    bool showPerformance = true;
    bool showQuickActions = true;
    bool showProfileSelector = true;
    bool showScreenshot = true;
    int overlayScale = 100; // 80..125 percent
    QString toggleOverlay = QStringLiteral("Meta+Shift+Z");
    QString toggleRecording = QStringLiteral("Meta+Shift+F9");
    QString toggleStreaming = QStringLiteral("Meta+Shift+F11");
    QString screenshot = QStringLiteral("Meta+Shift+F10");
    // Empty until instant replay exists. The overlay shows it as unavailable.
    QString toggleReplay;
    // Legacy selection fields. New code stores the stable display below and
    // keeps these in sync for the older MCP monitor tools.
    int monitorIndex = -1;
    QString monitorName;
    bool rememberMonitor = true;
    // "primary", a stable ID from the connector/EDID data, or empty for a
    // legacy setting that still has to be resolved once.
    QString displayId = QStringLiteral("primary");
    QString displayConnector;
    QString displayManufacturer;
    QString displayModel;
    QString displaySerial;
    bool hideFromCapture = true;
    int dimOpacity = 72; // 20..100
    bool showOnAllMonitors = false;

    bool operator==(const OverlaySettings &) const = default;
};

// A unified profile can contain recording, streaming, VR and audio settings.
// Stream keys are never stored in a profile. Destinations are references by ID
// and the active destination key is resolved from the live settings on apply.
struct UnifiedProfile {
    QString id;
    QString name;
    QString note;
    QString category;
    QString type = QStringLiteral("combined"); // recording, streaming, vr, combined
    bool builtin = false;

    bool hasRecording = false;
    QString recordingsDir; // empty keeps the current folder
    QString container = QStringLiteral("mkv");
    bool remuxToMp4 = false;
    VideoSettings recordingVideo;
    AudioProfile recordingAudio;

    bool hasStreaming = false;
    VideoSettings streamingVideo;
    AudioProfile streamingAudio;
    // Network and destination reference only. streamKey/destination keys are
    // stripped in serialisation and merged from the live settings on apply.
    StreamSettings stream;

    bool hasVr = false;
    bool vrEnabled = true;
    QString vrPreferredRuntime = QStringLiteral("auto");
    QString vrCaptureSource = QStringLiteral("auto");
    QString vrMirrorSource;
    bool vrRecordMirrorWhileStreaming = true;
    VideoSettings vrVideo;
    bool vrGameAudioRecording = true;
    bool vrGameAudioStreaming = true;
    bool vrHeadsetMicRecording = false;
    bool vrHeadsetMicStreaming = false;
    bool vrVirtualSpeakerRecording = true;
    bool vrVirtualSpeakerStreaming = true;

    QDateTime createdAt;
    QDateTime lastUsedAt;

    bool operator==(const UnifiedProfile &) const = default;
};

// Matches a running application to a profile. matchType is one of:
// name, process, exe, app_id or regex. All matching is case-insensitive
// except regex, which follows QRegularExpression defaults.
struct GameProfileAssignment {
    QString id;
    QString application; // display label
    QString matchType = QStringLiteral("name");
    QString pattern;
    QString profileId;
    bool enabled = true;
    int priority = 0; // higher wins when several assignments match
    bool autoStartRecording = false;
    bool autoStartStreaming = false;

    bool operator==(const GameProfileAssignment &) const = default;
};

// Optional automatic optimization. Nebula never changes game settings or the
// VR runtime. Adjustments are limited to recording/streaming configuration.
struct OptimizationSettings {
    bool automatic = false;
    bool allowBitrateReduction = true;
    bool allowFpsReduction = false;
    bool allowResolutionReduction = false;
    int cooldownSeconds = 30; // 5..600

    bool operator==(const OptimizationSettings &) const = default;
};

struct BenchmarkResult {
    QString id;
    QString kind; // encoder, capture, output, simultaneous
    QString label;
    QString timestamp;
    QString configSummary;
    QString encoder;
    double durationSeconds = 0.0;
    double averageFps = 0.0;
    double minimumFps = 0.0;
    double recordingKbps = 0.0;
    double cpuPercent = -1.0;
    double gpuPercent = -1.0;
    double gpuEncoderPercent = -1.0;
    int gpuMemoryUsedMb = 0;
    int droppedFrames = 0;
    int encoderLagFrames = 0;
    qint64 fileSizeBytes = 0;
    int width = 0;
    int height = 0;
    int fps = 0;
    QString codec;
    QStringList errors;

    bool operator==(const BenchmarkResult &) const = default;
};

struct AppSettings {
    int version = 3;

    QString recordingsDir;
    QString screenshotsDir;
    QString container = QStringLiteral("mkv");
    bool remuxToMp4 = false;

    // Recording storage. Filenames use {date}, {time}, {codec}, {resolution}
    // and {fps}; the date and time tokens use the formats below.
    QString filenameTemplate = QStringLiteral("{date}_{time}");
    QString dateFormat = QStringLiteral("yyyy-MM-dd");
    QString timeFormat = QStringLiteral("HH-mm-ss");
    int lowSpaceWarningGb = 10;
    // Preference only. Nebula never deletes a recording by itself; the value
    // lets a cleanup action suggest files older than this.
    bool autoCleanup = false;
    int cleanupKeepDays = 30;
    QVector<VideoPreset> customPresets;
    QVector<VideoPreset> customStreamPresets;

    SourceSettings recordingSource;
    VideoSettings recordingVideo;
    AudioProfile recordingAudio;

    VideoSettings streamingVideo;
    AudioProfile streamingAudio;
    StreamSettings stream;

    VrSettings vr;
    OverlaySettings overlay;

    // Phase 7 unified profiles and game assignments.
    QVector<UnifiedProfile> unifiedProfiles; // user profiles; built-ins are code
    QString activeProfileId;                 // last activated unified profile
    QString defaultProfileId = QStringLiteral("gaming-4k"); // profile restored when a game closes
    QVector<GameProfileAssignment> gameAssignments;
    bool autoProfileSwitching = true;
    bool legacyProfilesMigrated = false;
    OptimizationSettings optimization;
    QVector<BenchmarkResult> benchmarkResults; // latest results, bounded

    bool keyframeWhenStreaming = true;
    bool showTrayIcon = true;
    bool limitPreviewFps = true;

    // -------------------------------------------------------------- helpers --
    void sanitize();
    bool isValid() const;

    QJsonObject toJson() const;
    static AppSettings fromJson(const QJsonObject &obj);
    static AppSettings defaults();

    bool operator==(const AppSettings &) const = default;
};

// Persistence with atomic write and 0600 permissions (the file holds a stream key).
class SettingsStore {
public:
    explicit SettingsStore(QString path = QString());
    bool load(QString *error = nullptr);
    bool save(QString *error = nullptr) const;
    QString path() const { return m_path; }
    QString lastWarning() const { return m_lastWarning; }
    AppSettings &settings() { return m_settings; }
    const AppSettings &settings() const { return m_settings; }
    void setSettings(const AppSettings &s) { m_settings = s; }

private:
    QString m_path;
    AppSettings m_settings;
    // Accounts known to hold (or have held) a key in the system keyring, so
    // clears only touch entries that really exist instead of spawning
    // secret-tool for every empty destination on each settings save.
    mutable QSet<QString> m_keyringAccounts;
    QString m_lastWarning;
};

QString codecName(Codec c);
QString qualityName(QualityPreset p);
QString bitrateModeName(BitrateMode m);

// File base name from the template, without an extension. Invalid path
// characters are removed and an empty result falls back to "Recording".
QString recordingBaseName(const AppSettings &s, const VideoSettings &v,
                          const QDateTime &dt = QDateTime::currentDateTime());
QString streamProviderName(StreamProvider p);
QString streamProviderUrl(StreamProvider p);
int providerMaxKbps(StreamProvider p);

// Selectable ingestion servers per provider (UI and destination editor).
QVector<StreamServer> streamServers(StreamProvider p);
// Built-in streaming presets. They are templates: applying one validates the
// whole profile instead of silently adjusting unsupported values.
QVector<VideoPreset> builtInStreamPresets();
const VideoPreset *findStreamPreset(const QVector<VideoPreset> &custom, const QString &idOrName);

// A combined output profile sets recording and streaming independently. Audio
// rules are optional; when present they change only the named application
// inclusion/exclusion rules in each mixer.
struct CombinedProfile {
    QString id;
    QString name;
    QString note;
    QString recordingProfileId;
    QString streamingProfileId;
    bool builtin = true;
    bool configureVr = false;
    bool configureAudio = false;
    bool desktopAudioEnabled = true;
    QStringList recordingAppsIncluded;
    QStringList recordingAppsExcluded;
    QStringList streamingAppsIncluded;
    QStringList streamingAppsExcluded;
    bool configureDestination = false;
    StreamProvider provider = StreamProvider::YouTube;

    bool operator==(const CombinedProfile &) const = default;
};

QVector<CombinedProfile> builtInCombinedProfiles();
const CombinedProfile *findCombinedProfile(const QString &idOrName);

// Unified profiles (Phase 7). builtInUnifiedProfiles takes the detected
// hardware capability so built-in HEVC choices match the real encoder.
QJsonObject unifiedProfileToJson(const UnifiedProfile &p);
bool unifiedProfileFromJson(const QJsonObject &o, UnifiedProfile *out, QString *error = nullptr);
// True for an empty folder or an absolute folder under the current user's home
// or a normal user/removable/temporary mount. Used by every profile import path.
bool isSafeProfileRecordingsDir(const QString &dir);
const UnifiedProfile *findUnifiedProfile(const QVector<UnifiedProfile> &custom, const QString &idOrName);
QString profileTypeLabel(const QString &type);
const QStringList &profileTypes();

// Destination helpers. Legacy stream.provider/serverUrl/streamKey stay in sync
// with the active destination so old settings files and tools keep working.
StreamDestination *findStreamDestination(StreamSettings &s, const QString &idOrName);
const StreamDestination *findStreamDestination(const StreamSettings &s, const QString &idOrName);
StreamDestination *activeStreamDestination(StreamSettings &s);
const StreamDestination *activeStreamDestination(const StreamSettings &s);
void syncStreamFromActive(StreamSettings &s);
void syncActiveFromStream(StreamSettings &s);
void ensureStreamDestinations(StreamSettings &s);
QString cleanStreamDestinationId(const QString &raw);
QString trackListLabel(const TrackSelection &t);
QString audioChannelKey(bool desktop, bool mic, const QString &appNode);
QString appRoutingModeName(AppRoutingMode m);
bool appRoutingModeFromName(const QString &name, AppRoutingMode *mode);
bool validateAudioQuality(const AudioProfile &p, bool recording, QString *error = nullptr);

// Finds the stored selection for an application. The node name is matched
// first (same stream), then the stable application id, then the application
// name (same app, new stream or another instance).
const AppSelection *findAppSelection(const AudioProfile &p, const QString &appName,
                                     const QString &nodeName,
                                     const QString &appId = QString());

// True when the profile records this application. The routing mode decides the
// answer for applications that have no explicit entry yet.
bool appIncludedInProfile(const AudioProfile &p, const QString &appName, const QString &nodeName,
                          double *volume = nullptr, bool *muted = nullptr,
                          const QString &appId = QString());

// Updates or appends the selection for an application.
void setAppSelection(AudioProfile &p, const QString &appName, const QString &nodeName,
                     const QString &display, bool enabled, double volume,
                     const QString &appId = QString(), const QString &icon = QString(),
                     int processId = 0);
void setAppMuted(AudioProfile &p, const QString &appName, const QString &nodeName, bool muted,
                 const QString &appId = QString(), const QString &display = QString());
void setAppVolume(AudioProfile &p, const QString &appName, const QString &nodeName, double volume,
                  const QString &appId = QString(), const QString &display = QString());

// Applies a combined profile's app rules to one mixer only. Other applications
// follow the normal exclude-selected rule: they stay included unless listed in
// excluded. Included and excluded names are stored explicitly so a later
// change to the other mixer cannot alter this one.
void applyOutputAudioAppRules(AudioProfile &p, const QStringList &included,
                              const QStringList &excluded);

} // namespace nb
