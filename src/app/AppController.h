// SPDX-License-Identifier: GPL-3.0-or-later
// The single object the UI talks to: owns settings, engines and sessions, and
// keeps QML properties in sync with them.
#pragma once

#include "app/Models.h"
#include "audio/AudioEngine.h"
#include "capture/CaptureEngine.h"
#include "config/Config.h"
#include "encode/HardwareCaps.h"
#include "monitor/Performance.h"
#include "monitor/SystemMonitor.h"
#include "output/MediaSession.h"
#include "output/OutputSupport.h"
#include "overlay/GlobalShortcuts.h"
#include "stream/StreamSupport.h"
#include "vr/VrManager.h"

#include <QFileSystemWatcher>
#include <QJsonObject>
#include <QObject>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <memory>

class QQmlEngine;
class QScreen;

namespace nb {

class OverlayWindow;

class AppController : public QObject {
    Q_OBJECT

    Q_PROPERTY(VideoSettingsObject *recordingVideo READ recordingVideo CONSTANT)
    Q_PROPERTY(VideoSettingsObject *streamingVideo READ streamingVideo CONSTANT)
    Q_PROPERTY(VideoSettingsObject *vrVideo READ vrVideo CONSTANT)
    Q_PROPERTY(AudioProfileObject *recordingAudio READ recordingAudio CONSTANT)
    Q_PROPERTY(AudioProfileObject *streamingAudio READ streamingAudio CONSTANT)
    Q_PROPERTY(StreamSettingsObject *stream READ stream CONSTANT)
    Q_PROPERTY(VrSettingsObject *vr READ vr CONSTANT)
    Q_PROPERTY(GeneralSettingsObject *general READ general CONSTANT)

    Q_PROPERTY(AudioAppModel *audioApps READ audioApps CONSTANT)
    Q_PROPERTY(RecordingModel *recordings READ recordings CONSTANT)
    Q_PROPERTY(LogModel *logs READ logs CONSTANT)
    Q_PROPERTY(SystemMonitor *monitor READ monitor CONSTANT)

    Q_PROPERTY(bool recording READ isRecording NOTIFY stateChanged)
    Q_PROPERTY(bool streaming READ isStreaming NOTIFY stateChanged)
    Q_PROPERTY(bool busy READ isBusy NOTIFY stateChanged)
    Q_PROPERTY(bool previewActive READ previewActive NOTIFY captureChanged)
    Q_PROPERTY(QString previewSource READ previewSource NOTIFY previewChanged)

    Q_PROPERTY(QString recordingTime READ recordingTime NOTIFY statsChanged)
    Q_PROPERTY(QString recordingSize READ recordingSize NOTIFY statsChanged)
    Q_PROPERTY(QString recordingBitrate READ recordingBitrate NOTIFY statsChanged)
    Q_PROPERTY(QString recordingFps READ recordingFps NOTIFY statsChanged)
    Q_PROPERTY(int recordingDropped READ recordingDropped NOTIFY statsChanged)
    Q_PROPERTY(QString recordingEncoder READ recordingEncoder NOTIFY statsChanged)
    Q_PROPERTY(QString recordingProfileLabel READ recordingProfileLabel NOTIFY stateChanged)
    Q_PROPERTY(bool recordingPaused READ recordingPaused NOTIFY statsChanged)
    Q_PROPERTY(QString recordingError READ recordingError NOTIFY statsChanged)
    Q_PROPERTY(QString recordingErrorKind READ recordingErrorKind NOTIFY statsChanged)
    Q_PROPERTY(QVariantList recordingErrors READ recordingErrors NOTIFY statsChanged)
    Q_PROPERTY(qint64 recordingSizeBytes READ recordingSizeBytes NOTIFY statsChanged)
    Q_PROPERTY(int recordingDiskWriteKbps READ recordingDiskWriteKbps NOTIFY statsChanged)
    Q_PROPERTY(QString recordingResolution READ recordingResolution NOTIFY statsChanged)
    Q_PROPERTY(double recordingRemainingSeconds READ recordingRemainingSeconds NOTIFY statsChanged)
    Q_PROPERTY(QString streamResolution READ streamResolution NOTIFY statsChanged)
    Q_PROPERTY(QVariantMap outputAssessment READ outputAssessment NOTIFY assessmentChanged)
    Q_PROPERTY(QVariantList combinedProfiles READ combinedProfiles NOTIFY presetsChanged)
    Q_PROPERTY(QString streamTime READ streamTime NOTIFY statsChanged)
    Q_PROPERTY(QString streamBitrate READ streamBitrate NOTIFY statsChanged)
    Q_PROPERTY(int streamDropped READ streamDropped NOTIFY statsChanged)
    Q_PROPERTY(QString streamState READ streamState NOTIFY statsChanged)
    Q_PROPERTY(QString streamEncoder READ streamEncoder NOTIFY statsChanged)
    Q_PROPERTY(int streamTargetKbps READ streamTargetKbps NOTIFY statsChanged)
    Q_PROPERTY(int streamCurrentKbps READ streamCurrentKbps NOTIFY statsChanged)
    Q_PROPERTY(int streamUploadKbps READ streamUploadKbps NOTIFY statsChanged)
    Q_PROPERTY(double streamStability READ streamStability NOTIFY statsChanged)
    Q_PROPERTY(int streamNetworkDropped READ streamNetworkDropped NOTIFY statsChanged)
    Q_PROPERTY(int streamEncoderDropped READ streamEncoderDropped NOTIFY statsChanged)
    Q_PROPERTY(int streamCaptureDropped READ streamCaptureDropped NOTIFY statsChanged)
    Q_PROPERTY(int streamEncoderLag READ streamEncoderLag NOTIFY statsChanged)
    Q_PROPERTY(double streamEncodeMs READ streamEncodeMs NOTIFY statsChanged)
    Q_PROPERTY(double streamFps READ streamFps NOTIFY statsChanged)
    Q_PROPERTY(bool streamAudioActive READ streamAudioActive NOTIFY statsChanged)
    Q_PROPERTY(bool streamReconnecting READ streamReconnecting NOTIFY stateChanged)
    Q_PROPERTY(int streamReconnectAttempt READ streamReconnectAttempt NOTIFY statsChanged)
    Q_PROPERTY(int streamReconnectMax READ streamReconnectMax NOTIFY stateChanged)
    Q_PROPERTY(QString streamError READ streamError NOTIFY statsChanged)
    Q_PROPERTY(QString streamErrorKind READ streamErrorKind NOTIFY statsChanged)
    Q_PROPERTY(QString streamDestinationId READ streamDestinationId NOTIFY destinationsChanged)
    Q_PROPERTY(QString streamDestinationName READ streamDestinationName NOTIFY destinationsChanged)
    Q_PROPERTY(QVariantList streamDestinations READ streamDestinations NOTIFY destinationsChanged)
    Q_PROPERTY(QVariantList streamPresets READ streamPresets NOTIFY presetsChanged)
    Q_PROPERTY(QVariantList streamErrors READ streamErrors NOTIFY statsChanged)
    Q_PROPERTY(double captureFps READ captureFps NOTIFY captureChanged)

    Q_PROPERTY(QString captureLabel READ captureLabel NOTIFY captureChanged)
    Q_PROPERTY(QString captureDetail READ captureDetail NOTIFY captureChanged)
    Q_PROPERTY(QString sourceKindLabel READ sourceKindLabel NOTIFY captureChanged)
    Q_PROPERTY(int captureWidth READ captureWidth NOTIFY captureChanged)
    Q_PROPERTY(int captureHeight READ captureHeight NOTIFY captureChanged)
    Q_PROPERTY(double captureFps READ captureFps NOTIFY captureChanged)

    Q_PROPERTY(QString message READ message NOTIFY messageChanged)
    Q_PROPERTY(QString messageKind READ messageKind NOTIFY messageChanged)

    Q_PROPERTY(double micLevel READ micLevel NOTIFY metersChanged)
    Q_PROPERTY(double desktopLevel READ desktopLevel NOTIFY metersChanged)
    Q_PROPERTY(double appsLevel READ appsLevel NOTIFY metersChanged)
    Q_PROPERTY(double streamingMicLevel READ streamingMicLevel NOTIFY metersChanged)
    Q_PROPERTY(double streamingDesktopLevel READ streamingDesktopLevel NOTIFY metersChanged)
    Q_PROPERTY(double streamingAppsLevel READ streamingAppsLevel NOTIFY metersChanged)
    Q_PROPERTY(QVariantList micDevices READ micDevices NOTIFY devicesChanged)
    Q_PROPERTY(QVariantList sinkDevices READ sinkDevices NOTIFY devicesChanged)
    Q_PROPERTY(QVariantList micDeviceLabels READ micDeviceLabels NOTIFY devicesChanged)
    Q_PROPERTY(QVariantList micDeviceValues READ micDeviceValues NOTIFY devicesChanged)
    Q_PROPERTY(QVariantList sinkDeviceLabels READ sinkDeviceLabels NOTIFY devicesChanged)
    Q_PROPERTY(QVariantList sinkDeviceValues READ sinkDeviceValues NOTIFY devicesChanged)
    Q_PROPERTY(int audioChannelCount READ audioChannelCount NOTIFY devicesChanged)
    Q_PROPERTY(QString defaultInputDevice READ defaultInputDevice NOTIFY devicesChanged)
    Q_PROPERTY(QString defaultOutputDevice READ defaultOutputDevice NOTIFY devicesChanged)
    Q_PROPERTY(QString audioWarning READ audioWarning NOTIFY devicesChanged)

    Q_PROPERTY(QVariantMap caps READ caps NOTIFY capsChanged)
    Q_PROPERTY(bool capsReady READ capsReady NOTIFY capsChanged)
    Q_PROPERTY(QString engineSummary READ engineSummary NOTIFY capsChanged)

    Q_PROPERTY(bool vrActive READ vrActive NOTIFY vrStatusChanged)
    Q_PROPERTY(QString vrStatusText READ vrStatusText NOTIFY vrStatusChanged)
    Q_PROPERTY(QString vrRuntime READ vrRuntime NOTIFY vrStatusChanged)
    Q_PROPERTY(QString vrProcesses READ vrProcesses NOTIFY vrStatusChanged)
    Q_PROPERTY(bool eyeBufferSupported READ eyeBufferSupported NOTIFY vrStatusChanged)
    Q_PROPERTY(QString eyeBufferNote READ eyeBufferNote NOTIFY vrStatusChanged)
    Q_PROPERTY(QVariantMap vrStatusMap READ vrStatusMap NOTIFY vrStatusChanged)
    Q_PROPERTY(QVariantList vrSources READ vrSources NOTIFY vrStatusChanged)
    Q_PROPERTY(QVariantList vrProfiles READ vrProfiles NOTIFY vrStatusChanged)
    Q_PROPERTY(QVariantList vrAudioDevices READ vrAudioDevices NOTIFY devicesChanged)
    Q_PROPERTY(QVariantMap vrCaptureInfo READ vrCaptureInfoMap NOTIFY captureChanged)
    Q_PROPERTY(QVariantMap vrPerformance READ vrPerformanceMap NOTIFY statsChanged)
    Q_PROPERTY(bool vrMode READ vrModeActive NOTIFY vrStatusChanged)

    Q_PROPERTY(QVariantList unifiedProfiles READ unifiedProfiles NOTIFY profilesChanged)
    Q_PROPERTY(QString activeProfileId READ activeProfileId NOTIFY profilesChanged)
    Q_PROPERTY(QString activeProfileName READ activeProfileName NOTIFY profilesChanged)
    Q_PROPERTY(QVariantList gameProfileAssignments READ gameProfileAssignments NOTIFY profilesChanged)
    Q_PROPERTY(QVariantList detectedApplications READ detectedApplications NOTIFY gamesChanged)
    Q_PROPERTY(QVariantList detectedGames READ detectedGames NOTIFY gamesChanged)
    Q_PROPERTY(QString activeGameName READ activeGameName NOTIFY gamesChanged)
    Q_PROPERTY(bool autoProfileSwitching READ autoProfileSwitching NOTIFY profilesChanged)
    Q_PROPERTY(QVariantMap hardwareCapabilitiesMap READ hardwareCapabilities NOTIFY capsChanged)
    Q_PROPERTY(QVariantMap optimizationSettingsMap READ optimizationSettingsMap NOTIFY optimizationChanged)
    Q_PROPERTY(QVariantMap performanceAnalysisMap READ performanceAnalysisMap NOTIFY statsChanged)
    Q_PROPERTY(QVariantList benchmarkResults READ benchmarkResults NOTIFY benchmarksChanged)
    Q_PROPERTY(QString benchmarkRunning READ benchmarkRunning NOTIFY benchmarksChanged)

    Q_PROPERTY(int recoveryCount READ recoveryCount NOTIFY recoveryChanged)
    Q_PROPERTY(QString recordingsDir READ recordingsDir NOTIFY stateChanged)
    Q_PROPERTY(QVariantList videoPresets READ videoPresets NOTIFY presetsChanged)
    Q_PROPERTY(QString diskFreeText READ diskFreeText NOTIFY stateChanged)
    Q_PROPERTY(QString diskTotalText READ diskTotalText NOTIFY stateChanged)
    Q_PROPERTY(qint64 diskFreeBytes READ diskFreeBytes NOTIFY stateChanged)
    Q_PROPERTY(bool storageLow READ storageLow NOTIFY stateChanged)
    Q_PROPERTY(QString storageWarning READ storageWarning NOTIFY stateChanged)
    Q_PROPERTY(QString recordingSizeEstimate READ recordingSizeEstimate NOTIFY stateChanged)
    Q_PROPERTY(QString version READ version CONSTANT)
    Q_PROPERTY(QString layoutWarning READ layoutWarning NOTIFY captureChanged)

    Q_PROPERTY(bool overlayVisible READ overlayVisible NOTIFY overlayChanged)
    Q_PROPERTY(bool overlayAvailable READ overlayAvailable NOTIFY overlayChanged)
    Q_PROPERTY(bool overlayEnabled READ overlayEnabled NOTIFY overlayChanged)
    Q_PROPERTY(QString overlayBackend READ overlayBackend NOTIFY overlayChanged)
    Q_PROPERTY(QString shortcutBackend READ shortcutBackend NOTIFY overlayChanged)
    Q_PROPERTY(QString overlayStatusText READ overlayStatusText NOTIFY overlayChanged)
    Q_PROPERTY(QString overlayToggleShortcut READ overlayToggleShortcut NOTIFY overlayChanged)
    Q_PROPERTY(QString overlayRecordShortcut READ overlayRecordShortcut NOTIFY overlayChanged)
    Q_PROPERTY(QString overlayStreamShortcut READ overlayStreamShortcut NOTIFY overlayChanged)
    Q_PROPERTY(QString overlayScreenshotShortcut READ overlayScreenshotShortcut NOTIFY overlayChanged)
    Q_PROPERTY(QString overlayReplayShortcut READ overlayReplayShortcut NOTIFY overlayChanged)
    Q_PROPERTY(int overlayMonitorIndex READ overlayMonitorIndex NOTIFY overlayChanged)
    Q_PROPERTY(QString overlayMonitorName READ overlayMonitorName NOTIFY overlayChanged)
    Q_PROPERTY(QVariantList overlayMonitorLabels READ overlayMonitorLabels NOTIFY overlayChanged)
    Q_PROPERTY(bool overlayRememberMonitor READ overlayRememberMonitor NOTIFY overlayChanged)
    Q_PROPERTY(QVariantList overlayDisplays READ overlayDisplays NOTIFY displaysChanged)
    Q_PROPERTY(QStringList overlayDisplayLabels READ overlayDisplayLabels NOTIFY displaysChanged)
    Q_PROPERTY(QStringList overlayDisplayIds READ overlayDisplayIds NOTIFY displaysChanged)
    Q_PROPERTY(QString overlayDisplayId READ overlayDisplayId NOTIFY overlayChanged)
    Q_PROPERTY(QString overlayDisplayStatusText READ overlayDisplayStatusText NOTIFY displaysChanged)
    Q_PROPERTY(bool overlayDisplayAvailable READ overlayDisplayAvailable NOTIFY displaysChanged)
    Q_PROPERTY(bool overlayTestMode READ overlayTestMode NOTIFY overlayChanged)
    Q_PROPERTY(bool overlayHideFromCapture READ overlayHideFromCapture NOTIFY overlayChanged)
    Q_PROPERTY(bool overlayHideFromCaptureSupported READ overlayHideFromCaptureSupported NOTIFY overlayChanged)
    Q_PROPERTY(int overlayDimOpacity READ overlayDimOpacity NOTIFY overlayChanged)
    Q_PROPERTY(bool overlayShowReplay READ overlayShowReplay NOTIFY overlayChanged)
    Q_PROPERTY(bool overlayShowRecording READ overlayShowRecording NOTIFY overlayChanged)
    Q_PROPERTY(bool overlayShowStreaming READ overlayShowStreaming NOTIFY overlayChanged)
    Q_PROPERTY(bool overlayShowVr READ overlayShowVr NOTIFY overlayChanged)
    Q_PROPERTY(bool overlayShowPerformance READ overlayShowPerformance NOTIFY overlayChanged)
    Q_PROPERTY(bool overlayShowQuickActions READ overlayShowQuickActions NOTIFY overlayChanged)
    Q_PROPERTY(bool overlayShowProfileSelector READ overlayShowProfileSelector NOTIFY overlayChanged)
    Q_PROPERTY(bool overlayShowScreenshot READ overlayShowScreenshot NOTIFY overlayChanged)
    Q_PROPERTY(int overlayScale READ overlayScale NOTIFY overlayChanged)
    Q_PROPERTY(bool replayAvailable READ replayAvailable CONSTANT)
    Q_PROPERTY(QString replayStatusText READ replayStatusText CONSTANT)
    Q_PROPERTY(QString screenshotsDir READ screenshotsDir NOTIFY stateChanged)
    Q_PROPERTY(QString approvalId READ approvalId NOTIFY approvalChanged)
    Q_PROPERTY(QString approvalAction READ approvalAction NOTIFY approvalChanged)
    Q_PROPERTY(QString approvalDetail READ approvalDetail NOTIFY approvalChanged)

public:
    explicit AppController(QObject *parent = nullptr);
    ~AppController() override;

    void init();
    void setHeadless(bool headless) { m_headless = headless; }
    bool isHeadless() const { return m_headless; }
    void registerImageProviders(QQmlEngine *engine);
    void setOverlayWindow(OverlayWindow *window);
    bool hasOverlayWindow() const { return m_overlayWindow != nullptr; }

    // Overlay RPC used by the local IPC bridge, so the MCP server and the GUI
    // use one implementation. Returns the result or sets error.
    QJsonObject handleOverlayRpc(const QString &method, const QJsonObject &params,
                                 QString *error);

    VideoSettingsObject *recordingVideo() { return m_recordingVideo; }
    VideoSettingsObject *streamingVideo() { return m_streamingVideo; }
    VideoSettingsObject *vrVideo() { return m_vrVideo; }
    AudioProfileObject *recordingAudio() { return m_recordingAudio; }
    AudioProfileObject *streamingAudio() { return m_streamingAudio; }
    StreamSettingsObject *stream() { return m_stream; }
    VrSettingsObject *vr() { return m_vr; }
    GeneralSettingsObject *general() { return m_general; }

    AudioAppModel *audioApps() { return m_audioApps; }
    RecordingModel *recordings() { return m_recordings; }
    LogModel *logs() { return m_logs; }
    SystemMonitor *monitor() { return &m_monitor; }

    bool isRecording() const { return m_recorder != nullptr; }
    // True only while the network session is actually running. Reconnecting,
    // connecting and error states never claim to be live.
    bool isStreaming() const { return m_streamer != nullptr && m_streamer->isRunning(); }
    bool isBusy() const
    {
        return m_pendingRecord || m_pendingStream || (m_capture.busy() && !m_capture.running());
    }
    bool previewActive() const { return m_capture.running(); }
    QString previewSource() const;

    QString recordingTime() const { return m_recordingTime; }
    QString recordingSize() const { return m_recordingSize; }
    QString recordingBitrate() const { return m_recordingBitrate; }
    QString recordingFps() const { return m_recordingFps; }
    int recordingDropped() const { return m_recordingDropped; }
    QString recordingEncoder() const { return m_recordingEncoder; }
    QString recordingProfileLabel() const;
    QString recordingError() const { return m_recordingError; }
    QString recordingErrorKind() const { return m_recordingErrorKind; }
    QVariantList recordingErrors() const;
    qint64 recordingSizeBytes() const;
    int recordingDiskWriteKbps() const { return m_recordingDiskWriteKbps; }
    QString recordingResolution() const;
    double recordingRemainingSeconds() const;
    QString streamResolution() const;
    QVariantMap outputAssessment() const { return m_outputAssessment; }
    QVariantList combinedProfiles() const;
    QString streamTime() const { return m_streamTime; }
    QString streamBitrate() const { return m_streamBitrate; }
    int streamDropped() const { return m_streamDropped; }
    QString streamState() const { return m_streamState; }
    QString streamEncoder() const { return m_streamEncoder; }
    int streamTargetKbps() const { return m_streamTargetKbps; }
    int streamCurrentKbps() const { return m_streamCurrentKbps; }
    int streamUploadKbps() const { return m_streamUploadKbps; }
    double streamStability() const { return m_streamStability; }
    int streamNetworkDropped() const { return m_streamNetworkDropped; }
    int streamEncoderDropped() const { return m_streamEncoderDropped; }
    int streamCaptureDropped() const { return m_streamCaptureDropped; }
    int streamEncoderLag() const { return m_streamEncoderLag; }
    double streamEncodeMs() const { return m_streamEncodeMs; }
    double streamFps() const { return m_streamFps; }
    bool streamAudioActive() const { return m_streamAudioActive; }
    bool streamReconnecting() const { return m_streamReconnecting; }
    int streamReconnectAttempt() const { return m_streamReconnectAttempt; }
    int streamReconnectMax() const { return m_settings.stream.reconnectMaxAttempts; }
    QString streamError() const { return m_streamError; }
    QString streamErrorKind() const { return m_streamErrorKind; }
    QString streamDestinationId() const { return m_settings.stream.activeDestinationId; }
    QString streamDestinationName() const;
    QVariantList streamDestinations() const;
    QVariantList streamPresets() const;
    QVariantList streamErrors() const;

    QString captureLabel() const;
    QString captureDetail() const;
    int captureWidth() const;
    int captureHeight() const;
    double captureFps() const { return m_capture.capturedFps(); }
    QString sourceKindLabel() const;
    QString layoutWarning() const;

    QString message() const { return m_message; }
    QString messageKind() const { return m_messageKind; }

    double micLevel() const { return m_micLevel; }
    double desktopLevel() const { return m_desktopLevel; }
    double appsLevel() const { return m_appsLevel; }
    double streamingMicLevel() const { return m_streamingMicLevel; }
    double streamingDesktopLevel() const { return m_streamingDesktopLevel; }
    double streamingAppsLevel() const { return m_streamingAppsLevel; }
    QVariantList micDevices() const { return m_micDevices; }
    QVariantList sinkDevices() const { return m_sinkDevices; }
    QVariantList micDeviceLabels() const { return m_micDeviceLabels; }
    QVariantList micDeviceValues() const { return m_micDeviceValues; }
    QVariantList sinkDeviceLabels() const { return m_sinkDeviceLabels; }
    QVariantList sinkDeviceValues() const { return m_sinkDeviceValues; }
    int audioChannelCount() const { return m_audio.capturedChannelCount(); }
    QString defaultInputDevice() const { return m_audio.defaultSourceNode(); }
    QString defaultOutputDevice() const { return m_audio.defaultSinkNode(); }
    QString audioWarning() const;
    QVariantList audioBusLevels(bool recording) const;
    QStringList audioChannelKeys() const;
    double audioChannelLevel(const QString &key) const;
    // Changes the system default only when the user or MCP explicitly asks.
    bool setSystemDefaultAudioDevice(bool input, const QString &node, QString *error);

    QVariantMap caps() const { return m_capsMap; }
    bool capsReady() const { return m_capsReady; }
    QString engineSummary() const;

    bool vrActive() const { return m_vrManager.vrActive(); }
    QString vrStatusText() const { return m_vrManager.statusText(); }
    QString vrRuntime() const { return m_vrManager.runtimeName(); }
    QString vrProcesses() const { return m_vrManager.processesText(); }
    bool eyeBufferSupported() const { return m_vrManager.eyeBufferSupported(); }
    QString eyeBufferNote() const { return m_vrManager.eyeBufferNote(); }
    SourceSettings suggestedVrMirror() const { return m_vrManager.suggestedMirror(); }
    bool vrWindowProbeSupported() const { return m_vrManager.windowsProbeSupported(); }
    QString vrWindowProbeError() const { return m_vrManager.windowsProbeError(); }
    QVariantMap vrStatusMap() const;
    QVariantList vrSources() const;
    QVariantList vrProfiles() const;
    QVariantList vrAudioDevices() const;
    QVariantMap vrCaptureInfoMap() const;
    QVariantMap vrPerformanceMap() const;
    QVariantMap vrDiagnosticsMap() const;
    QVariantMap vrOpenXrMap() const;
    QVariantMap vrWivrnMap() const;
    QVariantMap vrAudioSettingsMap() const;
    QVariantMap vrSourceAssessment(const SourceSettings &source, const VideoSettings &video) const;
    bool applyVrAudioSettings(const QVariantMap &patch, QString *error = nullptr);
    bool setVrSource(const SourceSettings &source, const QString &windowId, const QString &windowClass,
                     int windowPid, int sourceWidth, int sourceHeight, QString *error = nullptr,
                     bool validateAvailability = true);
    bool activateVrProfile(const QString &idOrName, QString *error = nullptr);
    bool saveVrProfile(const QString &name, const QString &application = QString(),
                       QString *error = nullptr, bool replaceApplication = false);
    bool deleteVrProfile(const QString &idOrName, QString *error = nullptr);

    Q_INVOKABLE QVariantMap refreshVrSources();
    Q_INVOKABLE QVariantMap vrDiagnosticsInfo() const { return vrDiagnosticsMap(); }
    Q_INVOKABLE bool selectVrSource(const QString &id);
    Q_INVOKABLE void startVrCapture();
    Q_INVOKABLE void stopVrCapture();
    Q_INVOKABLE void startVrRecording();
    Q_INVOKABLE void stopVrRecording();
    Q_INVOKABLE void startVrStreaming();
    Q_INVOKABLE void stopVrStreaming();
    Q_INVOKABLE bool activateVrProfileById(const QString &id);
    Q_INVOKABLE bool saveCurrentVrProfile(const QString &name, const QString &application = QString());
    Q_INVOKABLE bool deleteVrProfileById(const QString &id);
    Q_INVOKABLE bool setVrAudioFlag(const QString &key, bool value);

    // ------------------------------------------------ Phase 7 profiles/games
    QVector<UnifiedProfile> allUnifiedProfilesInternal() const;
    QVariantList unifiedProfiles() const;
    QVariantMap unifiedProfileInfo(const QString &idOrName) const;
    QString activeProfileId() const { return m_settings.activeProfileId; }
    QString activeProfileName() const;
    QVariantList gameProfileAssignments() const;
    QVariantList detectedApplications() const
    {
        QVariantList list;
        for (const QVariantMap &m : m_runningApplications) list.append(m);
        return list;
    }
    QVariantList detectedGames() const
    {
        QVariantList list;
        for (const QVariantMap &m : m_detectedGames) list.append(m);
        return list;
    }
    QString activeGameName() const { return m_activeGameName; }
    bool autoProfileSwitching() const { return m_settings.autoProfileSwitching; }
    bool createUnifiedProfile(const QString &name, const QString &type, const QString &category,
                              const QString &note, const QString &baseId, QString *error = nullptr);
    bool updateUnifiedProfile(const QString &idOrName, const QVariantMap &patch, QString *error = nullptr);
    bool duplicateUnifiedProfile(const QString &idOrName, const QString &newName, QString *error = nullptr);
    bool deleteUnifiedProfile(const QString &idOrName, QString *error = nullptr);
    bool renameUnifiedProfile(const QString &idOrName, const QString &newName, QString *error = nullptr);
    bool activateUnifiedProfile(const QString &idOrName, QString *error = nullptr, bool automatic = false);
    bool setDefaultUnifiedProfile(const QString &idOrName, QString *error = nullptr);
    QString exportUnifiedProfileJson(const QString &idOrName, QString *error = nullptr) const;
    bool importUnifiedProfileJson(const QString &json, bool overwrite, QString *importedId = nullptr,
                                  bool *replaced = nullptr, QString *error = nullptr);
    bool importLegacyProfileSettings(const AppSettings &legacy, const QString &name,
                                     const QString &description, bool overwrite,
                                     QString *importedId = nullptr, bool *replaced = nullptr,
                                     QString *error = nullptr);
    bool assignProfileToApplication(const QString &profileId, const QString &application,
                                    const QString &matchType, const QString &pattern,
                                    bool autoStartRecording, bool autoStartStreaming, int priority,
                                    QString *error = nullptr);
    bool removeGameProfileAssignment(const QString &id, QString *error = nullptr);
    bool setGameProfileAssignment(const QString &application, const QString &profileId,
                                  QString *error = nullptr);
    bool setAutoProfileSwitchingEnabled(bool enabled);
    void refreshRunningApplications(bool force = false);
    QVariantMap gameProfileForApplication(const QString &application) const;
    void applyPendingProfileIfIdle();
    Q_INVOKABLE bool applyUnifiedProfile(const QString &idOrName);
    Q_INVOKABLE bool createProfileFromCurrent(const QString &name, const QString &type,
                                              const QString &category, const QString &note);
    Q_INVOKABLE bool updateProfileDetails(const QString &idOrName, const QString &newName,
                                          const QString &category, const QString &note);
    Q_INVOKABLE bool updateProfileFromCurrent(const QString &idOrName);
    Q_INVOKABLE bool duplicateProfileById(const QString &idOrName, const QString &newName);
    Q_INVOKABLE bool deleteProfileById(const QString &idOrName);
    Q_INVOKABLE bool renameProfileById(const QString &idOrName, const QString &newName);
    Q_INVOKABLE bool setDefaultProfileById(const QString &idOrName);
    Q_INVOKABLE QString exportProfileJsonText(const QString &idOrName);
    Q_INVOKABLE bool importProfileJsonText(const QString &json, bool overwrite);
    Q_INVOKABLE bool assignProfileToGame(const QString &profileId, const QString &application,
                                         const QString &matchType, const QString &pattern,
                                         bool autoStartRecording, bool autoStartStreaming);
    Q_INVOKABLE bool removeProfileAssignmentById(const QString &id);
    Q_INVOKABLE void setAutoSwitchEnabled(bool enabled);
    Q_INVOKABLE void refreshDetectedGames();

    // ------------------------------------------- Phase 7 performance/benchmark
    PerformanceSnapshot performanceSnapshot() const;
    QVariantMap hardwareCapabilities() const;
    QVariantMap encoderCapabilities() const;
    QVariantMap performanceStatusMap() const;
    QVariantList performanceRecommendations() const;
    QVariantMap performanceAnalysisMap() const;
    QVariantMap optimizationSettingsMap() const;
    bool setOptimizationSettingsMap(const QVariantMap &patch, QString *error = nullptr);
    QVariantMap runBenchmark(const QString &kind, double seconds, const QVariantMap &options,
                             QString *error = nullptr);
    QVariantList benchmarkResults() const;
    QString benchmarkRunning() const { return m_benchmarkRunning; }
    QVariantMap benchmarkComparisonJson() const;
    void runAutoOptimization();
    Q_INVOKABLE bool applyOptimizationPatch(const QVariantMap &patch);
    Q_INVOKABLE QVariantMap runPerformanceBenchmark(const QString &kind, int seconds);
    Q_INVOKABLE void clearBenchmarkResults();
    Q_INVOKABLE bool resetSettings(const QString &section);

    int recoveryCount() const { return m_recoveryCount; }
    QString recordingsDir() const { return m_settings.recordingsDir; }
    QVariantList videoPresets() const;
    QString diskFreeText() const;
    QString diskTotalText() const;
    qint64 diskFreeBytes() const;
    bool storageLow() const;
    QString storageWarning() const;
    QString recordingSizeEstimate() const;
    QString version() const { return QStringLiteral("1.0.0"); }

    bool overlayVisible() const { return m_overlayVisible; }
    bool overlayAvailable() const { return m_overlayWindow != nullptr; }
    bool overlayEnabled() const { return m_settings.overlay.enabled; }
    bool overlayTestMode() const { return m_overlayTestMode; }

    QVariantList overlayDisplays() const;
    QStringList overlayDisplayLabels() const;
    QStringList overlayDisplayIds() const;
    QString overlayDisplayId() const { return m_settings.overlay.displayId; }
    QString overlayDisplayStatusText() const;
    bool overlayDisplayAvailable() const;
    // The overlay window asks for the screen that the saved selection resolves
    // to. It never falls back to the cursor or another screen.
    QScreen *overlayTargetScreen(QString *reason = nullptr) const;
    QString overlayBackend() const;
    QString shortcutBackend() const { return m_shortcuts ? m_shortcuts->backend() : QString(); }
    QString overlayStatusText() const;
    QString overlayToggleShortcut() const { return m_settings.overlay.toggleOverlay; }
    QString overlayRecordShortcut() const { return m_settings.overlay.toggleRecording; }
    QString overlayStreamShortcut() const { return m_settings.overlay.toggleStreaming; }
    QString overlayScreenshotShortcut() const { return m_settings.overlay.screenshot; }
    QString overlayReplayShortcut() const { return m_settings.overlay.toggleReplay; }
    int overlayMonitorIndex() const { return m_settings.overlay.monitorIndex; }
    QString overlayMonitorName() const { return m_settings.overlay.monitorName; }
    QVariantList overlayMonitorLabels() const;
    bool overlayRememberMonitor() const { return m_settings.overlay.rememberMonitor; }
    bool overlayHideFromCapture() const { return m_settings.overlay.hideFromCapture; }
    bool overlayHideFromCaptureSupported() const;
    bool overlayShowReplay() const { return m_settings.overlay.showReplay; }
    bool overlayShowRecording() const { return m_settings.overlay.showRecording; }
    bool overlayShowStreaming() const { return m_settings.overlay.showStreaming; }
    bool overlayShowVr() const { return m_settings.overlay.showVr; }
    bool overlayShowPerformance() const { return m_settings.overlay.showPerformance; }
    bool overlayShowQuickActions() const { return m_settings.overlay.showQuickActions; }
    bool overlayShowProfileSelector() const { return m_settings.overlay.showProfileSelector; }
    bool overlayShowScreenshot() const { return m_settings.overlay.showScreenshot; }
    int overlayScale() const { return m_settings.overlay.overlayScale; }
    int overlayDimOpacity() const { return m_settings.overlay.dimOpacity; }
    bool replayAvailable() const { return false; }
    QString replayStatusText() const { return QStringLiteral("Instant replay is not implemented yet."); }
    QString screenshotsDir() const { return m_settings.screenshotsDir; }

    // Control API used by the MCP server. The GUI calls the same objects.
    AppSettings appSettings() const { return m_settings; }
    void applySettings(const AppSettings &settings);
    bool setSourceSettings(const SourceSettings &settings, QString *error);
    MediaSession::Stats recordingStats() const;
    MediaSession::Stats streamStats() const;
    bool pauseRecording();
    bool resumeRecording();
    bool selectOverlayDisplay(const QString &id, QString *error);
    bool openTestOverlay(const QString &id, QString *error);
    QJsonObject displaysJson() const;
    QJsonObject overlayDisplayJson() const;
    QJsonObject displayInformationJson(const QString &id) const;
    bool recordingPaused() const;
    bool renameRecordingFile(const QString &path, const QString &newName, QString *error);
    bool deleteRecordingFile(const QString &path, QString *error);
    bool recordingEligibility(const QString &path, QJsonObject *details, QString *error) const;
    QString approvalId() const { return m_approvalId; }
    QString approvalAction() const { return m_approvalAction; }
    QString approvalDetail() const { return m_approvalDetail; }
    void requestUserApproval(const QString &action, const QString &detail,
                             std::function<void(bool)> callback);
    // Blocking variant for the in-process MCP engine. The nested event loop
    // processes QML clicks and timers until the user answers or it expires.
    bool requestUserApprovalBlocking(const QString &action, const QString &detail,
                                     int timeoutMs);
    Q_INVOKABLE void resolveApproval(const QString &id, bool approved);

    Q_INVOKABLE void startRecording();
    Q_INVOKABLE void stopRecording();
    Q_INVOKABLE void toggleRecording();
    Q_INVOKABLE void startStreaming();
    Q_INVOKABLE void stopStreaming();
    Q_INVOKABLE void toggleStreaming();
    Q_INVOKABLE QVariantMap startRecordingAndStreaming();
    Q_INVOKABLE QVariantMap applyRecordingProfile(const QString &idOrName);
    Q_INVOKABLE QVariantMap applyCombinedProfile(const QString &idOrName);
    // Used by MCP diagnostics without changing the active settings.
    QVariantMap assessOutputsFor(const AppSettings &settings, bool requireStreamKey = false) const;
    OutputAssessment outputAssessmentFor(const AppSettings &settings, bool requireStreamKey = false) const;

    Q_INVOKABLE void showOverlay();
    Q_INVOKABLE void hideOverlay();
    Q_INVOKABLE void toggleOverlay();
    Q_INVOKABLE void setOverlayEnabled(bool enabled);
    Q_INVOKABLE QString setOverlayShortcut(const QString &id, const QString &sequence);
    Q_INVOKABLE QString resetOverlayShortcut(const QString &id);
    Q_INVOKABLE QString shortcutConflict(const QString &sequence, const QString &ignoreId = {}) const;
    Q_INVOKABLE QString keySequence(int key, int modifiers) const;
    Q_INVOKABLE void setOverlayMonitor(int index);
    Q_INVOKABLE void setOverlayDisplay(const QString &id);
    Q_INVOKABLE void testOverlayDisplay();
    Q_INVOKABLE void refreshDisplays();
    Q_INVOKABLE void setOverlayRememberMonitor(bool remember);
    Q_INVOKABLE void setOverlayHideFromCapture(bool enabled);
    Q_INVOKABLE void setOverlayDimOpacity(int opacity);
    Q_INVOKABLE void setOverlayElementVisible(const QString &element, bool visible);
    Q_INVOKABLE void setOverlayScale(int percent);
    Q_INVOKABLE void takeScreenshot();
    Q_INVOKABLE void raiseMainWindow();

    Q_INVOKABLE void chooseCaptureSource(int kind);
    Q_INVOKABLE void startPreview();
    Q_INVOKABLE void stopPreview();
    Q_INVOKABLE void useTestPattern();
    Q_INVOKABLE void setCustomPipeWireNode(const QString &node);
    Q_INVOKABLE void captureVrMirror();

    Q_INVOKABLE void refreshAudio();
    Q_INVOKABLE QStringList audioApplicationNames() const;
    Q_INVOKABLE void setSystemDefaultAudio(const QString &kind, const QString &node);
    Q_INVOKABLE void refreshRecordings();
    Q_INVOKABLE void removeRecording(int row);
    Q_INVOKABLE void removeRecordingPath(const QString &path);
    Q_INVOKABLE void openRecording(int row);
    Q_INVOKABLE void playRecording(int row);
    Q_INVOKABLE void playRecordingPath(const QString &path);
    Q_INVOKABLE void openRecordingLocation(int row);
    Q_INVOKABLE void openRecordingLocationPath(const QString &path);
    Q_INVOKABLE bool renameRecording(int row, const QString &newName);
    Q_INVOKABLE bool renameRecordingPath(const QString &path, const QString &newName);
    Q_INVOKABLE QVariantMap recordingDetails(int row) const;
    Q_INVOKABLE QVariantMap recordingDetailsForPath(const QString &path) const;
    Q_INVOKABLE void applyVideoPreset(const QString &id);
    Q_INVOKABLE void saveVideoPreset(const QString &name);
    Q_INVOKABLE void deleteVideoPreset(const QString &id);

    // Streaming controls used by the Streaming page and overlay.
    Q_INVOKABLE QVariantList streamServerList(int provider) const;
    Q_INVOKABLE QVariantMap createStreamDestination(const QString &name, int provider,
                                                    const QString &serverUrl,
                                                    const QString &streamKey,
                                                    bool supportsHevc = false);
    Q_INVOKABLE QVariantMap updateStreamDestination(const QString &id, const QString &name,
                                                    int provider, const QString &serverUrl,
                                                    const QString &streamKey, bool clearKey,
                                                    bool supportsHevc = false);
    Q_INVOKABLE bool deleteStreamDestination(const QString &id);
    Q_INVOKABLE bool setActiveStreamDestination(const QString &id);
    Q_INVOKABLE QVariantMap testStreamConnection(const QString &destinationId = QString()) const;
    Q_INVOKABLE QVariantMap applyStreamVideo(const QVariantMap &patch);
    Q_INVOKABLE QVariantMap applyStreamOptions(const QVariantMap &patch);
    Q_INVOKABLE QVariantMap streamPresetStatus(const QString &id) const;
    Q_INVOKABLE QVariantMap applyStreamPreset(const QString &id);
    Q_INVOKABLE QVariantMap saveStreamPreset(const QString &name);
    Q_INVOKABLE bool deleteStreamPreset(const QString &id);
    Q_INVOKABLE void openRecordingsFolder();
    Q_INVOKABLE void recoverAll();
    Q_INVOKABLE void runDiagnostics();
    Q_INVOKABLE void saveNow();
    Q_INVOKABLE void dismissMessage();
    Q_INVOKABLE QString formatBytes(qint64 bytes) const;
    Q_INVOKABLE bool discoverVrMirror();

signals:
    void stateChanged();
    void statsChanged();
    void captureChanged();
    void previewChanged();
    void messageChanged();
    void approvalChanged();
    void metersChanged();
    void devicesChanged();
    void capsChanged();
    void vrStatusChanged();
    void recoveryChanged();
    void presetsChanged();
    void destinationsChanged();
    void overlayChanged();
    void displaysChanged();
    void assessmentChanged();
    void profilesChanged();
    void gamesChanged();
    void optimizationChanged();
    void benchmarksChanged();

private:
    void loadSettings();
    void markDirty();
    void showMessage(const QString &text, const QString &kind);
    bool ensureCapture();
    void startRecorderInternal();
    void startStreamerInternal();
    void startStreamingAttempt(bool reconnect);
    void handleStreamStartFailure(const QString &error);
    void scheduleStreamReconnect(const QString &error);
    void recordStreamError(const QString &message, const QString &kind);
    void applyAutoBitrate(int targetKbps, const QString &reason);
    void recordRecordingError(const QString &message, const QString &kind);
    void refreshOutputAssessment();
    void captureTarget(int *width, int *height, int *fps) const;
    QString redactStreamText(const QString &text) const;
    QVariantMap destinationJson(const StreamDestination &d) const;
    QVariantMap presetJson(const VideoPreset &p, bool builtin) const;
    bool validateStreamVideoForActive(const VideoSettings &v, QString *error,
                                      QStringList *warnings) const;
    void onCaptureStarted();
    void onCaptureFailed(const QString &message);
    void onAudioNodesChanged();
    void updateMeters();
    void tick();
    void updateStats();
    void refreshRecovery();
    void rebuildDevices();
    void saveScreenshotNow();
    void startOverlayIpc();
    void syncAudioProfiles();
    AudioProfile effectiveAudioProfile(const AudioProfile &base, bool recording) const;
    void onVrHeadsetChanged(bool connected);
    void onVrSessionChanged(bool running);
    void onVrAppStarted(const QString &name, int pid);
    void onVrAppStopped(const QString &name, int pid);
    void onVrWindowsChanged();
    void autoSelectVrMirror();
    void stopVrOutputs(const QString &reason);
    void triggerVrRecovery();
    void connectDisplaySignals(QScreen *screen);
    void onDisplaysChanged();
    void migrateOverlayDisplay();
    QScreen *findOverlayScreen(QString *reason) const;
    QScreen *findScreenForId(const QString &id, QString *reason) const;
    QString stableDisplayId(const QScreen *screen) const;
    QString displayLabel(const QScreen *screen, int index) const;
    QJsonObject displayObject(const QScreen *screen, int index) const;
    bool isPrimaryDisplay(const QScreen *screen) const;
    void refreshPrimaryDisplay();
    QScreen *primaryOverlayScreen() const;
    bool showOverlayInternal(bool test, const QString &testDisplayId = {}, QString *outError = nullptr);
    SourceSettings activeSource() const;
    const VideoSettings &activeRecordingVideo() const;
    bool vrModeActive() const;
    void stopAutoStartedOutputsForGame();
    bool profileSwitchWouldInterrupt(const QString &targetId, QString *reason) const;
    void migrateLegacyProfiles();

    SettingsStore m_store;
    AppSettings m_settings;
    HardwareCaps m_caps;
    bool m_capsReady = false;
    QVariantMap m_capsMap;

    CaptureEngine m_capture;
    AudioEngine m_audio;
    VrManager m_vrManager;
    SystemMonitor m_monitor;
    MediaSession *m_recorder = nullptr;
    MediaSession *m_streamer = nullptr;
    bool m_stoppingRecording = false;
    bool m_stoppingStreaming = false;
    bool m_streamUserStopping = false;
    bool m_streamReconnecting = false;
    bool m_streamBitrateRestart = false;
    bool m_streamAdaptiveActive = false;
    int m_streamReconnectAttempt = 0;
    int m_streamAutoTargetKbps = 0;
    int m_streamTargetKbps = 0;
    int m_streamCurrentKbps = 0;
    int m_streamUploadKbps = 0;
    double m_streamStability = 100.0;
    int m_streamNetworkDropped = 0;
    int m_streamEncoderDropped = 0;
    int m_streamCaptureDropped = 0;
    int m_streamEncoderLag = 0;
    double m_streamEncodeMs = 0.0;
    double m_streamFps = 0.0;
    bool m_streamAudioActive = false;
    int m_streamLastNetDrops = 0;
    int m_streamLastEncoderLag = 0;
    qint64 m_streamLiveSinceMs = 0;
    qint64 m_streamLastBitrateSampleMs = 0;
    QString m_streamError;
    QString m_streamErrorKind;
    struct StreamErrorEntry {
        qint64 timeMs = 0;
        QString message;
        QString kind;
    };
    QVector<StreamErrorEntry> m_streamErrors;
    AdaptiveBitrate m_adaptive;

    VideoSettingsObject *m_recordingVideo = nullptr;
    VideoSettingsObject *m_streamingVideo = nullptr;
    VideoSettingsObject *m_vrVideo = nullptr;
    AudioProfileObject *m_recordingAudio = nullptr;
    AudioProfileObject *m_streamingAudio = nullptr;
    StreamSettingsObject *m_stream = nullptr;
    VrSettingsObject *m_vr = nullptr;
    GeneralSettingsObject *m_general = nullptr;
    AudioAppModel *m_audioApps = nullptr;
    RecordingModel *m_recordings = nullptr;
    LogModel *m_logs = nullptr;
    OverlayWindow *m_overlayWindow = nullptr;
    GlobalShortcuts *m_shortcuts = nullptr;
    class OverlayIpcServer *m_overlayIpc = nullptr;
    bool m_headless = false;

    QTimer m_saveTimer;
    QTimer m_tickTimer;
    QTimer m_messageTimer;
    QTimer m_audioRefreshTimer;
    QTimer m_displayTimer;
    QTimer m_streamReconnectTimer;
    QTimer m_gameTimer;
    QTimer m_optimizationTimer;

    QVector<QVariantMap> m_runningApplications;
    QVector<QVariantMap> m_detectedGames;
    QVector<QVariantMap> m_optimizationLog;
    QHash<QString, QDateTime> m_profileLastUsed;
    QString m_autoProfileId;
    QString m_previousProfileId;
    QString m_activeGameSignature;
    QString m_manualOverrideSignature;
    QString m_pendingProfileId;
    bool m_pendingProfileIsRestore = false;
    QString m_activeGameName;
    bool m_autoStartedRecording = false;
    bool m_autoStartedStreaming = false;
    qint64 m_lastGameScanMs = 0;
    qint64 m_lastOptimizationMs = 0;
    QString m_benchmarkRunning;
    QString m_benchmarkError;
    QJsonObject m_benchmarkExtra;

    bool m_pendingRecord = false;
    bool m_pendingStream = false;
    QString m_message;
    QString m_messageKind = QStringLiteral("info");
    QString m_approvalId;
    QString m_approvalAction;
    QString m_approvalDetail;
    std::function<void(bool)> m_approvalCallback;
    QTimer m_approvalTimer;
    QString m_recordingTime = QStringLiteral("00:00:00");
    QString m_recordingSize = QStringLiteral("0 B");
    QString m_recordingBitrate = QStringLiteral("--");
    QString m_recordingFps = QStringLiteral("0");
    QString m_recordingEncoder;
    int m_recordingDropped = 0;
    QString m_recordingError;
    QString m_recordingErrorKind;
    struct RecordingErrorEntry {
        qint64 timeMs = 0;
        QString message;
        QString kind;
    };
    QVector<RecordingErrorEntry> m_recordingErrors;
    int m_recordingDiskWriteKbps = 0;
    qint64 m_lastRecordingBytes = 0;
    qint64 m_lastRecordingSampleMs = 0;
    int m_captureRequestedWidth = 0;
    int m_captureRequestedHeight = 0;
    int m_captureRequestedFps = 0;
    bool m_captureRequestedCursor = true;
    QVariantMap m_outputAssessment;
    QString m_streamTime = QStringLiteral("00:00:00");
    QString m_streamBitrate = QStringLiteral("--");
    int m_streamDropped = 0;
    QString m_streamState = QStringLiteral("Offline");
    QString m_streamEncoder;
    double m_micLevel = 0.0;
    double m_desktopLevel = 0.0;
    double m_appsLevel = 0.0;
    double m_streamingMicLevel = 0.0;
    double m_streamingDesktopLevel = 0.0;
    double m_streamingAppsLevel = 0.0;
    QVariantList m_micDevices;
    QVariantList m_sinkDevices;
    QVariantList m_micDeviceLabels;
    QVariantList m_micDeviceValues;
    QVariantList m_sinkDeviceLabels;
    QVariantList m_sinkDeviceValues;
    int m_recoveryCount = 0;
    quint64 m_previewToken = 0;
    quint64 m_lastPreviewVersion = 0;
    bool m_defaultsApplied = false;
    bool m_overlayVisible = false;
    bool m_overlayTestMode = false;
    QString m_testDisplayId;
    QString m_shownScreenName;
    QString m_displaySignature;
    QString m_lastDisplayWarning;
    QString m_primaryConnector;
    QFileSystemWatcher m_screenConfigWatcher;
    bool m_displaySignalsConnected = false;
    bool m_overlayMigrated = false;
    bool m_pendingScreenshot = false;
    int m_screenshotAttempts = 0;
    QString m_lastRecordingPath;
    CaptureKind m_previousKind = CaptureKind::Desktop;
    CaptureKind m_requestedKind = CaptureKind::Desktop;
    bool m_vrCaptureLost = false;
    bool m_vrResumeRecording = false;
    bool m_vrResumeStreaming = false;
    bool m_vrResumePreview = false;
    bool m_vrMirrorMissing = false;
    QString m_vrMirrorWindowId;
    bool m_vrSessionWasActive = false;
    QString m_vrLastAppName;
};

} // namespace nb
