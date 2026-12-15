// SPDX-License-Identifier: GPL-3.0-or-later
// VR awareness and runtime integration. Phase 6 records the desktop mirror of
// a VR session (WiVRn/Monado/SteamVR) and reports direct OpenXR eye-buffer
// capture as unsupported until a runtime-compatible implementation exists.
#pragma once

#include "config/Config.h"
#include "vr/VrWindowProbe.h"

#include <QDBusMessage>
#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVector>

namespace nb {

struct VrAppInfo {
    QString name;
    QString process;
    QString exe;
    QString api;      // "OpenXR" or "OpenVR"
    QString runtime;  // e.g. "OpenXR (WiVRn)"
    int pid = 0;
    qint64 startedMs = 0;
};

struct VrRuntimeInfo {
    QString name;
    QString libraryPath;
    QString filePath;
    QString source;
    QString version;
    bool available = false;
    bool active = false;
};

struct VrWivrnInfo {
    bool installed = false;
    bool serverRunning = false;
    bool dashboardRunning = false;
    bool serviceRegistered = false;
    bool headsetConnected = false;
    bool sessionRunning = false;
    bool pairingEnabled = false;
    bool encryptionEnabled = true;
    bool debugGui = false;
    QString version;
    QString systemName;
    QString headsetName;
    QString encoder;
    QString openvrCompatPath;
    QString openvrCompatKind;
    QString logPath;
    QStringList logSummary;
    QString activeRuntimeNote;
    QString error;
    int bitrateBps = 0;
    double preferredRefreshRate = 0.0;
    double scale = 0.0;
    QVariantList availableRefreshRates;
    QStringList supportedCodecs;
};

struct VrOpenVrInfo {
    bool configFound = false;
    bool runtimeAvailable = false;
    bool xrizer = false;
    bool openComposite = false;
    bool steamvr = false;
    QString configPath;
    QString runtimePath;
    QString vrclientPath;
};

struct VrStatus {
    bool active = false;         // headset connected, session running or VR app
    bool runtimeRunning = false; // VR runtime process/service is running
    bool wivrn = false;          // WiVRn is available or running
    bool monado = false;
    bool steamvr = false;
    QStringList processes;
    QString activeRuntime;       // selected OpenXR runtime manifest
    QString runtimeName;
    QString runtimeLibrary;
    QString runtimeSource;
    bool openxrLoaderAvailable = false;
    QVector<VrRuntimeInfo> runtimes;
    VrOpenVrInfo openvr;
    VrWivrnInfo wivrnInfo;
    QVector<VrAppInfo> apps;
    VrAppInfo app;               // primary running VR application
    QVector<VrWindowInfo> windows;
    bool appFpsAvailable = false;
    double appFps = 0.0;
    bool simulated = false;
    QString mirrorNote;
    bool eyeBufferCaptureSupported = false;
    QString eyeBufferStatus = QStringLiteral("unsupported");
    QString eyeBufferNote;
    QString eyeBufferInvestigation;
    QStringList errors;
    qint64 refreshedMs = 0;
};

class VrManager : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool vrActive READ vrActive NOTIFY changed)
    Q_PROPERTY(QString statusText READ statusText NOTIFY changed)
    Q_PROPERTY(QString runtimeName READ runtimeName NOTIFY changed)
    Q_PROPERTY(QString processes READ processesText NOTIFY changed)
    Q_PROPERTY(bool eyeBufferSupported READ eyeBufferSupported NOTIFY changed)
    Q_PROPERTY(QString eyeBufferNote READ eyeBufferNote NOTIFY changed)

public:
    explicit VrManager(QObject *parent = nullptr);
    ~VrManager() override;

    void refresh();
    void refreshSources(bool waitForProbe = false);
    const VrStatus &status() const { return m_status; }

    bool vrActive() const { return m_status.active; }
    bool runtimeActive() const { return m_status.runtimeRunning; }
    bool headsetConnected() const { return m_status.wivrnInfo.headsetConnected; }
    bool sessionRunning() const { return m_status.wivrnInfo.sessionRunning; }
    QString statusText() const;
    QString runtimeName() const { return m_status.runtimeName; }
    QString processesText() const { return m_status.processes.join(QStringLiteral(", ")); }
    bool eyeBufferSupported() const { return m_status.eyeBufferCaptureSupported; }
    QString eyeBufferNote() const { return m_status.eyeBufferNote; }

    // Guesses the mirror source for the current runtime from detected windows.
    SourceSettings suggestedMirror() const;
    VrWindowInfo primaryMirrorWindow() const;
    bool windowsProbeSupported() const;
    QString windowsProbeError() const;

private slots:
    void onWivrnPropertiesChanged(QDBusMessage message);
    void onWivrnServerError(QDBusMessage message);

signals:
    void changed();
    void appStarted(const QString &name, int pid);
    void appStopped(const QString &name, int pid);
    void headsetChanged(bool connected);
    void sessionChanged(bool running);
    void windowsChanged();

private:
    void detect(VrStatus &next);
    void loadTestState(VrStatus &next, bool *hasTestWindows);
    void detectOpenXr(VrStatus &next);
    void detectOpenVr(VrStatus &next);
    void detectWivrn(VrStatus &next);
    void detectApps(VrStatus &next);
    void classifyWindows(VrStatus &next);
    void readWivrnLog(VrWivrnInfo &info);
    void updateStatus(VrStatus &&next);

    VrWindowProbe *m_probe = nullptr;
    VrStatus m_status;
    QString m_lastSignature;
    QHash<int, qint64> m_appStart;
    QHash<int, QString> m_appNames;
    bool m_hadAppsSignature = false;
    QString m_wivrnVersion;
    bool m_wivrnVersionChecked = false;
    qint64 m_lastProbeMs = 0;
    qint64 m_lastRefreshMs = 0;
};

} // namespace nb
