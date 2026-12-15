// SPDX-License-Identifier: GPL-3.0-or-later
// QML facing settings objects and list models. Every setter writes straight into
// the AppSettings structure and notifies the controller, which persists with a
// short debounce.
#pragma once

#include "audio/AudioEngine.h"
#include "config/Config.h"
#include "encode/HardwareCaps.h"
#include "output/Remux.h"

#include <QAbstractListModel>
#include <QImage>
#include <QObject>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <memory>

namespace nb {

class VideoSettingsObject : public QObject {
    Q_OBJECT
    Q_PROPERTY(int width READ width WRITE setWidth NOTIFY changed)
    Q_PROPERTY(int height READ height WRITE setHeight NOTIFY changed)
    Q_PROPERTY(int fps READ fps WRITE setFps NOTIFY changed)
    Q_PROPERTY(int codecIndex READ codecIndex WRITE setCodecIndex NOTIFY changed)
    Q_PROPERTY(int encoderIndex READ encoderIndex WRITE setEncoderIndex NOTIFY changed)
    Q_PROPERTY(bool tenBit READ tenBit WRITE setTenBit NOTIFY changed)
    Q_PROPERTY(bool tenBitAvailable READ tenBitAvailable NOTIFY changed)
    Q_PROPERTY(bool hardwareAvailable READ hardwareAvailable NOTIFY changed)
    Q_PROPERTY(bool fullRange READ fullRange WRITE setFullRange NOTIFY changed)
    Q_PROPERTY(bool recordCursor READ recordCursor WRITE setRecordCursor NOTIFY changed)
    Q_PROPERTY(int modeIndex READ modeIndex WRITE setModeIndex NOTIFY changed)
    Q_PROPERTY(int qualityIndex READ qualityIndex WRITE setQualityIndex NOTIFY changed)
    Q_PROPERTY(int bitrateKbps READ bitrateKbps WRITE setBitrateKbps NOTIFY changed)
    Q_PROPERTY(int minBitrateKbps READ minBitrateKbps WRITE setMinBitrateKbps NOTIFY changed)
    Q_PROPERTY(int maxBitrateKbps READ maxBitrateKbps WRITE setMaxBitrateKbps NOTIFY changed)
    Q_PROPERTY(int keyframeSeconds READ keyframeSeconds WRITE setKeyframeSeconds NOTIFY changed)
    Q_PROPERTY(int maxFileSizeMb READ maxFileSizeMb WRITE setMaxFileSizeMb NOTIFY changed)
    Q_PROPERTY(int colorFormatIndex READ colorFormatIndex WRITE setColorFormatIndex NOTIFY changed)
    Q_PROPERTY(int scalingIndex READ scalingIndex WRITE setScalingIndex NOTIFY changed)
    Q_PROPERTY(QString encoderPreset READ encoderPreset WRITE setEncoderPreset NOTIFY changed)
    Q_PROPERTY(QStringList encoderPresetOptions READ encoderPresetOptions NOTIFY changed)
    Q_PROPERTY(QString customOptions READ customOptions WRITE setCustomOptions NOTIFY changed)
    Q_PROPERTY(QString colorFormatLabel READ colorFormatLabel NOTIFY changed)
    Q_PROPERTY(QString scalingLabel READ scalingLabel NOTIFY changed)
    Q_PROPERTY(int cropLeft READ cropLeft WRITE setCropLeft NOTIFY changed)
    Q_PROPERTY(int cropTop READ cropTop WRITE setCropTop NOTIFY changed)
    Q_PROPERTY(int cropRight READ cropRight WRITE setCropRight NOTIFY changed)
    Q_PROPERTY(int cropBottom READ cropBottom WRITE setCropBottom NOTIFY changed)
    Q_PROPERTY(QString aspectRatio READ aspectRatio WRITE setAspectRatio NOTIFY changed)
    Q_PROPERTY(QString summary READ summary NOTIFY changed)
    Q_PROPERTY(QString modeLabel READ modeLabel NOTIFY changed)
    Q_PROPERTY(QString codecLabel READ codecLabel NOTIFY changed)
    Q_PROPERTY(QString encoderLabel READ encoderLabel NOTIFY changed)
    Q_PROPERTY(QString qualityLabel READ qualityLabel NOTIFY changed)
    Q_PROPERTY(QString resolutionLabel READ resolutionLabel NOTIFY changed)
    Q_PROPERTY(int targetKbps READ targetKbps NOTIFY changed)
    Q_PROPERTY(QString targetBitrateText READ targetBitrateText NOTIFY changed)
    Q_PROPERTY(QString estimateText READ estimateText NOTIFY changed)
    Q_PROPERTY(QString estimateNote READ estimateNote NOTIFY changed)

public:
    VideoSettingsObject(VideoSettings *target, const HardwareCaps *caps,
                        std::function<void()> onEdit, QObject *parent = nullptr);

    int width() const { return m_v->width; }
    int height() const { return m_v->height; }
    int fps() const { return m_v->fps; }
    int codecIndex() const { return int(m_v->codec); }
    int encoderIndex() const { return int(m_v->encoder); }
    bool tenBit() const { return m_v->tenBit; }
    bool tenBitAvailable() const;
    bool hardwareAvailable() const;
    bool fullRange() const { return m_v->range == ColorRange::Full; }
    bool recordCursor() const { return m_v->recordCursor; }
    int modeIndex() const { return int(m_v->mode); }
    int qualityIndex() const { return int(m_v->quality); }
    int bitrateKbps() const { return m_v->bitrateKbps; }
    int minBitrateKbps() const { return m_v->minBitrateKbps; }
    int maxBitrateKbps() const { return m_v->maxBitrateKbps; }
    int keyframeSeconds() const { return m_v->keyframeSeconds; }
    int maxFileSizeMb() const { return m_v->maxFileSizeMb; }
    int colorFormatIndex() const;
    int scalingIndex() const;
    QString encoderPreset() const { return m_v->encoderPreset; }
    QStringList encoderPresetOptions() const;
    QString customOptions() const { return m_v->customOptions; }
    int cropLeft() const { return m_v->cropLeft; }
    int cropTop() const { return m_v->cropTop; }
    int cropRight() const { return m_v->cropRight; }
    int cropBottom() const { return m_v->cropBottom; }
    QString aspectRatio() const { return m_v->aspectRatio; }
    QString colorFormatLabel() const;
    QString scalingLabel() const;

    QString summary() const;
    QString modeLabel() const;
    QString codecLabel() const;
    QString encoderLabel() const;
    QString qualityLabel() const;
    QString resolutionLabel() const;
    int targetKbps() const;
    QString targetBitrateText() const;
    QString estimateText() const;
    QString estimateNote() const;

    void setWidth(int v);
    void setHeight(int v);
    void setFps(int v);
    void setCodecIndex(int v);
    void setEncoderIndex(int v);
    void setTenBit(bool v);
    void setFullRange(bool v);
    void setRecordCursor(bool v);
    void setModeIndex(int v);
    void setQualityIndex(int v);
    void setBitrateKbps(int v);
    void setMinBitrateKbps(int v);
    void setMaxBitrateKbps(int v);
    void setKeyframeSeconds(int v);
    void setMaxFileSizeMb(int v);
    void setColorFormatIndex(int v);
    void setScalingIndex(int v);
    void setEncoderPreset(const QString &v);
    void setCustomOptions(const QString &v);
    void setCropLeft(int v);
    void setCropTop(int v);
    void setCropRight(int v);
    void setCropBottom(int v);
    void setAspectRatio(const QString &v);

    Q_INVOKABLE void setResolution(int width, int height);
    Q_INVOKABLE void applyQualityPreset(int preset);
    Q_INVOKABLE QString estimateForMinutes(int minutes) const;
    Q_INVOKABLE QString estimateForDuration(int minutes, bool qualityWarning) const;
    Q_INVOKABLE void refreshDerived();

    VideoSettings *target() const { return m_v; }

signals:
    void changed();

private:
    void touch();

    VideoSettings *m_v = nullptr;
    const HardwareCaps *m_caps = nullptr;
    std::function<void()> m_onEdit;
};

class AudioProfileObject : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool micEnabled READ micEnabled WRITE setMicEnabled NOTIFY changed)
    Q_PROPERTY(QString micNode READ micNode WRITE setMicNode NOTIFY changed)
    Q_PROPERTY(double micVolume READ micVolume WRITE setMicVolume NOTIFY changed)
    Q_PROPERTY(bool micMuted READ micMuted WRITE setMicMuted NOTIFY changed)
    Q_PROPERTY(bool micMonitor READ micMonitor WRITE setMicMonitor NOTIFY changed)
    Q_PROPERTY(double micMonitorVolume READ micMonitorVolume WRITE setMicMonitorVolume NOTIFY changed)
    Q_PROPERTY(double micGainDb READ micGainDb WRITE setMicGainDb NOTIFY changed)
    Q_PROPERTY(bool micNoiseSuppression READ micNoiseSuppression WRITE setMicNoiseSuppression NOTIFY changed)
    Q_PROPERTY(bool micNoiseGateEnabled READ micNoiseGateEnabled WRITE setMicNoiseGateEnabled NOTIFY changed)
    Q_PROPERTY(double micNoiseGateThresholdDb READ micNoiseGateThresholdDb WRITE setMicNoiseGateThresholdDb NOTIFY changed)
    Q_PROPERTY(bool micCompressorEnabled READ micCompressorEnabled WRITE setMicCompressorEnabled NOTIFY changed)
    Q_PROPERTY(double micCompressorThresholdDb READ micCompressorThresholdDb WRITE setMicCompressorThresholdDb NOTIFY changed)
    Q_PROPERTY(double micCompressorRatio READ micCompressorRatio WRITE setMicCompressorRatio NOTIFY changed)
    Q_PROPERTY(QString micChannel READ micChannel WRITE setMicChannel NOTIFY changed)
    Q_PROPERTY(int micChannelIndex READ micChannelIndex WRITE setMicChannelIndex NOTIFY changed)
    Q_PROPERTY(bool desktopEnabled READ desktopEnabled WRITE setDesktopEnabled NOTIFY changed)
    Q_PROPERTY(QString desktopSink READ desktopSink WRITE setDesktopSink NOTIFY changed)
    Q_PROPERTY(double desktopVolume READ desktopVolume WRITE setDesktopVolume NOTIFY changed)
    Q_PROPERTY(bool desktopMuted READ desktopMuted WRITE setDesktopMuted NOTIFY changed)
    Q_PROPERTY(bool appsEnabled READ appsEnabled WRITE setAppsEnabled NOTIFY changed)
    Q_PROPERTY(bool appsFollowDefault READ appsFollowDefault WRITE setAppsFollowDefault NOTIFY changed)
    Q_PROPERTY(double appsVolume READ appsVolume WRITE setAppsVolume NOTIFY changed)
    Q_PROPERTY(bool appsMuted READ appsMuted WRITE setAppsMuted NOTIFY changed)
    Q_PROPERTY(int appModeIndex READ appModeIndex WRITE setAppModeIndex NOTIFY changed)
    Q_PROPERTY(QString appMode READ appMode NOTIFY changed)
    Q_PROPERTY(int trackCount READ trackCount WRITE setTrackCount NOTIFY changed)
    Q_PROPERTY(QVariantList tracks READ tracks NOTIFY changed)
    Q_PROPERTY(QString audioCodec READ audioCodec WRITE setAudioCodec NOTIFY changed)
    Q_PROPERTY(int audioCodecIndex READ audioCodecIndex WRITE setAudioCodecIndex NOTIFY changed)
    Q_PROPERTY(int audioSampleRate READ audioSampleRate WRITE setAudioSampleRate NOTIFY changed)
    Q_PROPERTY(int audioChannels READ audioChannels WRITE setAudioChannels NOTIFY changed)
    Q_PROPERTY(int audioBitrateKbps READ audioBitrateKbps WRITE setAudioBitrateKbps NOTIFY changed)

public:
    AudioProfileObject(AudioProfile *target, bool allowTracks, std::function<void()> onEdit,
                       QObject *parent = nullptr);

    bool micEnabled() const { return m_a->micEnabled; }
    QString micNode() const { return m_a->micNode; }
    double micVolume() const { return m_a->micVolume; }
    bool micMuted() const { return m_a->micMuted; }
    bool micMonitor() const { return m_a->micMonitor; }
    double micMonitorVolume() const { return m_a->micMonitorVolume; }
    double micGainDb() const { return m_a->micGainDb; }
    bool micNoiseSuppression() const { return m_a->micNoiseSuppression; }
    bool micNoiseGateEnabled() const { return m_a->micNoiseGateEnabled; }
    double micNoiseGateThresholdDb() const { return m_a->micNoiseGateThresholdDb; }
    bool micCompressorEnabled() const { return m_a->micCompressorEnabled; }
    double micCompressorThresholdDb() const { return m_a->micCompressorThresholdDb; }
    double micCompressorRatio() const { return m_a->micCompressorRatio; }
    QString micChannel() const { return m_a->micChannel; }
    int micChannelIndex() const;
    bool desktopEnabled() const { return m_a->desktopEnabled; }
    QString desktopSink() const { return m_a->desktopSink; }
    double desktopVolume() const { return m_a->desktopVolume; }
    bool desktopMuted() const { return m_a->desktopMuted; }
    bool appsEnabled() const { return m_a->appsEnabled; }
    bool appsFollowDefault() const { return m_a->appsFollowDefault; }
    double appsVolume() const { return m_a->appsVolume; }
    bool appsMuted() const { return m_a->appsMuted; }
    int appModeIndex() const { return int(m_a->appMode); }
    QString appMode() const { return appRoutingModeName(m_a->appMode); }
    int trackCount() const { return m_a->trackCount; }
    QVariantList tracks() const;
    QString audioCodec() const { return m_a->audioCodec; }
    int audioCodecIndex() const { return m_a->audioCodec == QStringLiteral("opus") ? 1 : 0; }
    int audioSampleRate() const { return m_a->audioSampleRate; }
    int audioChannels() const { return m_a->audioChannels; }
    int audioBitrateKbps() const { return m_a->audioBitrateKbps; }

    void setMicEnabled(bool v);
    void setMicNode(const QString &v);
    void setMicVolume(double v);
    void setMicMuted(bool v);
    void setMicMonitor(bool v);
    void setMicMonitorVolume(double v);
    void setMicGainDb(double v);
    void setMicNoiseSuppression(bool v);
    void setMicNoiseGateEnabled(bool v);
    void setMicNoiseGateThresholdDb(double v);
    void setMicCompressorEnabled(bool v);
    void setMicCompressorThresholdDb(double v);
    void setMicCompressorRatio(double v);
    void setMicChannel(const QString &v);
    void setMicChannelIndex(int v);
    void setDesktopEnabled(bool v);
    void setDesktopSink(const QString &v);
    void setDesktopVolume(double v);
    void setDesktopMuted(bool v);
    void setAppsEnabled(bool v);
    void setAppsFollowDefault(bool v);
    void setAppsVolume(double v);
    void setAppsMuted(bool v);
    void setAppModeIndex(int v);
    void setTrackCount(int v);
    void setAudioCodec(const QString &v);
    void setAudioCodecIndex(int v);
    void setAudioSampleRate(int v);
    void setAudioChannels(int v);
    void setAudioBitrateKbps(int v);

    Q_INVOKABLE void setTrack(int index, const QString &channel, bool enabled);
    Q_INVOKABLE bool trackEnabled(int index, const QString &channel) const;
    Q_INVOKABLE QString trackLabel(int index) const;
    Q_INVOKABLE void setTrackName(int index, const QString &name);
    Q_INVOKABLE void setTrackVolume(int index, double volume);
    Q_INVOKABLE void setTrackApp(int index, const QString &app, bool enabled);
    Q_INVOKABLE void refreshDerived() { emit changed(); }

    AudioProfile *target() const { return m_a; }

signals:
    void changed();

private:
    void touch();
    AudioProfile *m_a = nullptr;
    bool m_allowTracks = false;
    std::function<void()> m_onEdit;
};

class StreamSettingsObject : public QObject {
    Q_OBJECT
    Q_PROPERTY(int providerIndex READ providerIndex WRITE setProviderIndex NOTIFY changed)
    Q_PROPERTY(QString serverUrl READ serverUrl WRITE setServerUrl NOTIFY changed)
    Q_PROPERTY(QString streamKey READ streamKey WRITE setStreamKey NOTIFY changed)
    Q_PROPERTY(QString effectiveUrl READ effectiveUrl NOTIFY changed)
    Q_PROPERTY(QString defaultUrl READ defaultUrl NOTIFY changed)
    Q_PROPERTY(bool previewEnabled READ previewEnabled WRITE setPreviewEnabled NOTIFY changed)
    Q_PROPERTY(bool autoReconnect READ autoReconnect NOTIFY changed)
    Q_PROPERTY(int reconnectMaxAttempts READ reconnectMaxAttempts NOTIFY changed)
    Q_PROPERTY(int reconnectInitialDelayMs READ reconnectInitialDelayMs NOTIFY changed)
    Q_PROPERTY(int reconnectMaxDelayMs READ reconnectMaxDelayMs NOTIFY changed)
    Q_PROPERTY(int autoBitrateMinKbps READ autoBitrateMinKbps NOTIFY changed)
    Q_PROPERTY(int autoBitrateMaxKbps READ autoBitrateMaxKbps NOTIFY changed)

public:
    StreamSettingsObject(StreamSettings *target, std::function<void()> onEdit,
                         QObject *parent = nullptr);

    int providerIndex() const { return int(m_s->provider); }
    QString serverUrl() const { return m_s->serverUrl; }
    QString streamKey() const { return m_s->streamKey; }
    QString effectiveUrl() const;
    QString defaultUrl() const { return streamProviderUrl(m_s->provider); }
    bool previewEnabled() const { return m_s->previewEnabled; }
    bool autoReconnect() const { return m_s->autoReconnect; }
    int reconnectMaxAttempts() const { return m_s->reconnectMaxAttempts; }
    int reconnectInitialDelayMs() const { return m_s->reconnectInitialDelayMs; }
    int reconnectMaxDelayMs() const { return m_s->reconnectMaxDelayMs; }
    int autoBitrateMinKbps() const { return m_s->autoBitrateMinKbps; }
    int autoBitrateMaxKbps() const { return m_s->autoBitrateMaxKbps; }

    void setProviderIndex(int v);
    void setServerUrl(const QString &v);
    void setStreamKey(const QString &v);
    void setPreviewEnabled(bool v);
    Q_INVOKABLE void refreshDerived() { emit changed(); }

    StreamSettings *target() const { return m_s; }

signals:
    void changed();

private:
    StreamSettings *m_s = nullptr;
    std::function<void()> m_onEdit;
};

class VrSettingsObject : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY changed)
    Q_PROPERTY(bool autoSwitch READ autoSwitch WRITE setAutoSwitch NOTIFY changed)
    Q_PROPERTY(QString profileName READ profileName WRITE setProfileName NOTIFY changed)
    Q_PROPERTY(QString mirrorLabel READ mirrorLabel NOTIFY changed)
    Q_PROPERTY(bool recordMirrorWhileStreaming READ recordMirrorWhileStreaming WRITE setRecordMirrorWhileStreaming NOTIFY changed)
    Q_PROPERTY(QString captureMode READ captureMode WRITE setCaptureMode NOTIFY changed)
    Q_PROPERTY(QString activeProfileId READ activeProfileId NOTIFY changed)
    Q_PROPERTY(bool stopOnSessionEnd READ stopOnSessionEnd WRITE setStopOnSessionEnd NOTIFY changed)
    Q_PROPERTY(bool autoRecoverCapture READ autoRecoverCapture WRITE setAutoRecoverCapture NOTIFY changed)
    Q_PROPERTY(bool gameAudioRecording READ gameAudioRecording WRITE setGameAudioRecording NOTIFY changed)
    Q_PROPERTY(bool gameAudioStreaming READ gameAudioStreaming WRITE setGameAudioStreaming NOTIFY changed)
    Q_PROPERTY(bool headsetMicRecording READ headsetMicRecording WRITE setHeadsetMicRecording NOTIFY changed)
    Q_PROPERTY(bool headsetMicStreaming READ headsetMicStreaming WRITE setHeadsetMicStreaming NOTIFY changed)
    Q_PROPERTY(bool virtualSpeakerRecording READ virtualSpeakerRecording WRITE setVirtualSpeakerRecording NOTIFY changed)
    Q_PROPERTY(bool virtualSpeakerStreaming READ virtualSpeakerStreaming WRITE setVirtualSpeakerStreaming NOTIFY changed)

public:
    VrSettingsObject(VrSettings *target, std::function<void()> onEdit, QObject *parent = nullptr);

    bool enabled() const { return m_v->enabled; }
    bool autoSwitch() const { return m_v->autoSwitch; }
    QString profileName() const { return m_v->profileName; }
    QString mirrorLabel() const { return m_v->mirror.label; }
    bool recordMirrorWhileStreaming() const { return m_v->recordMirrorWhileStreaming; }
    QString captureMode() const { return m_v->captureMode; }
    QString activeProfileId() const { return m_v->activeProfileId; }
    bool stopOnSessionEnd() const { return m_v->stopOnSessionEnd; }
    bool autoRecoverCapture() const { return m_v->autoRecoverCapture; }
    bool gameAudioRecording() const { return m_v->gameAudioRecording; }
    bool gameAudioStreaming() const { return m_v->gameAudioStreaming; }
    bool headsetMicRecording() const { return m_v->headsetMicRecording; }
    bool headsetMicStreaming() const { return m_v->headsetMicStreaming; }
    bool virtualSpeakerRecording() const { return m_v->virtualSpeakerRecording; }
    bool virtualSpeakerStreaming() const { return m_v->virtualSpeakerStreaming; }

    void setEnabled(bool v);
    void setAutoSwitch(bool v);
    void setProfileName(const QString &v);
    void setRecordMirrorWhileStreaming(bool v);
    void setCaptureMode(const QString &v);
    void setStopOnSessionEnd(bool v);
    void setAutoRecoverCapture(bool v);
    void setGameAudioRecording(bool v);
    void setGameAudioStreaming(bool v);
    void setHeadsetMicRecording(bool v);
    void setHeadsetMicStreaming(bool v);
    void setVirtualSpeakerRecording(bool v);
    void setVirtualSpeakerStreaming(bool v);
    Q_INVOKABLE void refreshDerived() { emit changed(); }

    VrSettings *target() const { return m_v; }

signals:
    void changed();

private:
    VrSettings *m_v = nullptr;
    std::function<void()> m_onEdit;
};

class GeneralSettingsObject : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString recordingsDir READ recordingsDir WRITE setRecordingsDir NOTIFY changed)
    Q_PROPERTY(QString screenshotsDir READ screenshotsDir WRITE setScreenshotsDir NOTIFY changed)
    Q_PROPERTY(bool mp4Copy READ mp4Copy WRITE setMp4Copy NOTIFY changed)
    Q_PROPERTY(bool limitPreviewFps READ limitPreviewFps WRITE setLimitPreviewFps NOTIFY changed)
    Q_PROPERTY(QString filenameTemplate READ filenameTemplate WRITE setFilenameTemplate NOTIFY changed)
    Q_PROPERTY(QString dateFormat READ dateFormat WRITE setDateFormat NOTIFY changed)
    Q_PROPERTY(QString timeFormat READ timeFormat WRITE setTimeFormat NOTIFY changed)
    Q_PROPERTY(int lowSpaceWarningGb READ lowSpaceWarningGb WRITE setLowSpaceWarningGb NOTIFY changed)
    Q_PROPERTY(bool autoCleanup READ autoCleanup WRITE setAutoCleanup NOTIFY changed)
    Q_PROPERTY(int cleanupKeepDays READ cleanupKeepDays WRITE setCleanupKeepDays NOTIFY changed)
    Q_PROPERTY(QString filenamePreview READ filenamePreview NOTIFY changed)
    Q_PROPERTY(QString configPath READ configPath CONSTANT)
    Q_PROPERTY(QString logPath READ logPath CONSTANT)

public:
    GeneralSettingsObject(AppSettings *target, QString configPath, std::function<void()> onEdit,
                          QObject *parent = nullptr);

    QString recordingsDir() const { return m_s->recordingsDir; }
    QString screenshotsDir() const { return m_s->screenshotsDir; }
    bool mp4Copy() const { return m_s->container == QStringLiteral("mp4"); }
    bool limitPreviewFps() const { return m_s->limitPreviewFps; }
    QString filenameTemplate() const { return m_s->filenameTemplate; }
    QString dateFormat() const { return m_s->dateFormat; }
    QString timeFormat() const { return m_s->timeFormat; }
    int lowSpaceWarningGb() const { return m_s->lowSpaceWarningGb; }
    bool autoCleanup() const { return m_s->autoCleanup; }
    int cleanupKeepDays() const { return m_s->cleanupKeepDays; }
    QString filenamePreview() const;
    QString configPath() const { return m_configPath; }
    QString logPath() const;

    void setRecordingsDir(const QString &v);
    void setScreenshotsDir(const QString &v);
    void setMp4Copy(bool v);
    void setLimitPreviewFps(bool v);
    void setFilenameTemplate(const QString &v);
    void setDateFormat(const QString &v);
    void setTimeFormat(const QString &v);
    void setLowSpaceWarningGb(int v);
    void setAutoCleanup(bool v);
    void setCleanupKeepDays(int v);
    Q_INVOKABLE void refreshDerived() { emit changed(); }

signals:
    void changed();

private:
    AppSettings *m_s = nullptr;
    QString m_configPath;
    std::function<void()> m_onEdit;
};

// The application table from the Audio page: one row per application, with an
// independent enable flag and volume for recording and for streaming.
class AudioAppModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int count READ count NOTIFY refreshed)
public:
    enum Roles {
        AppNameRole = Qt::UserRole + 1,
        NodeRole,
        DisplayRole,
        RecEnabledRole,
        RecVolumeRole,
        StreamEnabledRole,
        StreamVolumeRole,
        LevelRole,
        LiveRole,
        AppIdRole,
        IconRole,
        ProcessIdRole,
        OutputRole,
        RecMutedRole,
        StreamMutedRole,
    };

    AudioAppModel(AudioProfile *recording, AudioProfile *streaming,
                  AudioEngine *engine, std::function<void()> onEdit, QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    Q_INVOKABLE void refresh();
    Q_INVOKABLE void setRecEnabled(int row, bool enabled);
    Q_INVOKABLE void setStreamEnabled(int row, bool enabled);
    Q_INVOKABLE void setRecVolume(int row, double volume);
    Q_INVOKABLE void setStreamVolume(int row, double volume);
    Q_INVOKABLE void setRecMuted(int row, bool muted);
    Q_INVOKABLE void setStreamMuted(int row, bool muted);
    Q_INVOKABLE void updateMeters();
    Q_INVOKABLE int count() const { return int(m_rows.size()); }

signals:
    void refreshed();

public:
    struct Row {
        QString appName;
        QString nodeName;
        QString display;
        QString appId;
        QString icon;
        QString outputSink;
        int processId = 0;
        bool live = false;
    };

    void setProfiles(AudioProfile *recording, AudioProfile *streaming);

private:
    void rebuild();

    AudioProfile *m_recording = nullptr;
    AudioProfile *m_streaming = nullptr;
    AudioEngine *m_engine = nullptr;
    std::function<void()> m_onEdit;
    QVector<Row> m_rows;
    mutable QHash<QString, float> m_levels;
};

class RecordingModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int fileCount READ fileCount NOTIFY refreshed)
    Q_PROPERTY(int totalFileCount READ totalFileCount NOTIFY refreshed)
    Q_PROPERTY(int count READ count NOTIFY refreshed)
public:
    enum Roles {
        NameRole = Qt::UserRole + 1,
        PathRole,
        SizeTextRole,
        DurationTextRole,
        DateTextRole,
        ResolutionRole,
        CodecRole,
        AudioTracksRole,
        ThumbnailRole,
        RecoveredRole,
        ExistsRole,
        FpsRole,
        BitrateRole,
        LocationRole,
        SizeBytesRole,
        DurationSecondsRole,
        ModifiedRole,
        MetadataRole,
    };

    explicit RecordingModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    Q_INVOKABLE void refresh(const QString &dir);
    void setSettings(const AppSettings *settings) { m_settings = settings; }
    Q_INVOKABLE QString pathAt(int row) const;
    Q_INVOKABLE int rowForPath(const QString &path) const;
    Q_INVOKABLE QVariantMap get(int row) const;
    Q_INVOKABLE bool removeAt(int row);
    Q_INVOKABLE void setSearch(const QString &text);
    Q_INVOKABLE void setSort(const QString &field, bool descending = true);
    Q_INVOKABLE int count() const { return int(m_entries.size()); }
    Q_INVOKABLE int totalCount() const { return int(m_all.size()); }
    int fileCount() const { return int(m_entries.size()); }
    int totalFileCount() const { return int(m_all.size()); }
    QString directory() const { return m_dir; }
    QString search() const { return m_search; }
    QString sortField() const { return m_sortField; }
    bool sortDescending() const { return m_sortDesc; }
    Q_INVOKABLE QString thumbnailKeyAt(int row) const;
    QImage thumbnail(const QString &path) const;
    void setThumbnail(const QString &path, const QImage &image);

signals:
    void refreshed();

private:
    struct Entry {
        QString path;
        QString name;
        qint64 size = 0;
        MediaInfo info;
        QDateTime modified;
        bool recovered = false;
        bool exists = true;
    };
    void applyView();
    QString m_dir;
    const AppSettings *m_settings = nullptr;
    QString m_search;
    QString m_sortField = QStringLiteral("date");
    bool m_sortDesc = true;
    QVector<Entry> m_all;
    QVector<Entry> m_entries;
    mutable QHash<QString, QImage> m_thumbs;
};

class LogModel : public QAbstractListModel {
    Q_OBJECT
public:
    explicit LogModel(QObject *parent = nullptr);
    int rowCount(const QModelIndex &parent = {}) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    Q_INVOKABLE void refresh();
};

} // namespace nb
