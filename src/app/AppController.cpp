// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/AppController.h"

#include "config/BitratePlanner.h"
#include "config/SecretStore.h"
#include "core/Core.h"
#include "output/Recovery.h"
#include "output/RecordingIdentity.h"
#include "overlay/KWinCaptureRule.h"
#include "overlay/OverlayIpc.h"
#include "overlay/OverlayWindow.h"

#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QCursor>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QEventLoop>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QKeySequence>
#include <QQmlEngine>
#include <QIcon>
#include <QQuickImageProvider>
#include <QRegularExpression>
#include <QScreen>
#include <QHostAddress>
#include <QSslSocket>
#include <QTcpSocket>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QTimer>
#include <QUrl>
#include <QWindow>
#include <QtConcurrent>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace nb {
namespace {

class PreviewProvider : public QQuickImageProvider {
public:
    explicit PreviewProvider(CaptureEngine *engine)
        : QQuickImageProvider(QQuickImageProvider::Image)
        , m_engine(engine)
    {
    }

    QImage requestImage(const QString &id, QSize *size, const QSize &requested) override
    {
        Q_UNUSED(id);
        QImage image = m_engine->previewImage(960);
        if (size)
            *size = image.size();
        if (!image.isNull() && requested.isValid() && requested.width() > 0)
            image = image.scaled(requested, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        return image;
    }

private:
    CaptureEngine *m_engine = nullptr;
};

class AppIconProvider : public QQuickImageProvider {
public:
    AppIconProvider()
        : QQuickImageProvider(QQuickImageProvider::Image)
    {
    }

    QImage requestImage(const QString &id, QSize *size, const QSize &requested) override
    {
        const QString name = QUrl::fromPercentEncoding(id.toUtf8()).trimmed();
        QIcon icon;
        if (!name.isEmpty()) {
            icon = QIcon::fromTheme(name);
            if (icon.isNull())
                icon = QIcon::fromTheme(name.toLower());
            if (icon.isNull() && name.contains(QLatin1Char('.')))
                icon = QIcon::fromTheme(name.section(QLatin1Char('.'), 0, 0).toLower());
        }
        QImage image;
        if (!icon.isNull()) {
            const int px = requested.isValid() && requested.width() > 0 ? requested.width() : 32;
            image = icon.pixmap(px, px).toImage();
        }
        if (size)
            *size = image.size();
        return image;
    }
};

class ThumbnailProvider : public QQuickImageProvider {
public:
    explicit ThumbnailProvider(RecordingModel *model)
        : QQuickImageProvider(QQuickImageProvider::Image)
        , m_model(model)
    {
    }

    QImage requestImage(const QString &id, QSize *size, const QSize &requested) override
    {
        const QString path = QUrl::fromPercentEncoding(id.toUtf8());
        QImage image = m_model->thumbnail(path);
        if (size)
            *size = image.size();
        if (!image.isNull() && requested.isValid() && requested.width() > 0)
            image = image.scaled(requested, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        return image;
    }

private:
    RecordingModel *m_model = nullptr;
};

QString kindLabel(CaptureKind kind)
{
    switch (kind) {
    case CaptureKind::Desktop: return QStringLiteral("Entire desktop");
    case CaptureKind::Window: return QStringLiteral("Application window");
    case CaptureKind::PipeWireNode: return QStringLiteral("PipeWire node");
    case CaptureKind::VrMirror: return QStringLiteral("VR mirror");
    case CaptureKind::TestPattern: return QStringLiteral("Test pattern");
    }
    return {};
}

QString captureKindKey(CaptureKind kind)
{
    switch (kind) {
    case CaptureKind::Desktop: return QStringLiteral("desktop");
    case CaptureKind::Window: return QStringLiteral("window");
    case CaptureKind::PipeWireNode: return QStringLiteral("pipewire_node");
    case CaptureKind::VrMirror: return QStringLiteral("vr_mirror");
    case CaptureKind::TestPattern: return QStringLiteral("test_pattern");
    }
    return QStringLiteral("desktop");
}

bool isVrAudioNode(const AudioNodeInfo &n)
{
    const QString text = (n.nodeName + QLatin1Char(' ') + n.label + QLatin1Char(' ')
                          + n.appName + QLatin1Char(' ') + n.sinkName).toLower();
    return text.contains(QStringLiteral("wivrn")) || text.contains(QStringLiteral("monado"))
           || text.contains(QStringLiteral("wivrn-server"));
}

bool vrAppNameMatch(const QString &candidate, const QVector<VrAppInfo> &apps)
{
    const QString c = candidate.trimmed().toLower();
    if (c.isEmpty())
        return false;
    for (const VrAppInfo &a : apps) {
        QStringList names{a.name, a.process, QFileInfo(a.exe).fileName(), QFileInfo(a.exe).completeBaseName()};
        for (const QString &name : names) {
            const QString t = name.trimmed().toLower();
            if (t.size() < 2)
                continue;
            if (c == t || c.contains(t) || t.contains(c))
                return true;
        }
    }
    return false;
}

bool audioAppMatchesVr(const AudioNodeInfo &app, const VrStatus &st)
{
    if (st.apps.isEmpty())
        return false;
    for (const VrAppInfo &a : st.apps) {
        if (a.pid > 0 && app.processId == a.pid)
            return true;
    }
    for (const QString &field : {app.appName, app.appId, app.nodeName, app.label}) {
        if (vrAppNameMatch(field, st.apps))
            return true;
    }
    return false;
}

// A change in any of these values means the Settings preview and the saved
// selection have to be checked again. Qt has no refresh-rate change signal, so
// the display timer compares this signature.
QString screenSignature()
{
    QStringList parts;
    for (QScreen *s : QGuiApplication::screens()) {
        const QRect g = s->geometry();
        const QRect a = s->availableGeometry();
        parts << QStringLiteral("%1|%2,%3,%4,%5|%6,%7,%8,%9|%10|%11|%12|%13|%14|%15")
                     .arg(s->name())
                     .arg(g.x()).arg(g.y()).arg(g.width()).arg(g.height())
                     .arg(a.x()).arg(a.y()).arg(a.width()).arg(a.height())
                     .arg(s->refreshRate(), 0, 'f', 3)
                     .arg(s->devicePixelRatio(), 0, 'f', 3)
                     .arg(s->manufacturer(), s->model(), s->serialNumber())
                     .arg(s->orientation());
    }
    QScreen *primary = QGuiApplication::primaryScreen();
    parts << QStringLiteral("primary:%1").arg(primary ? primary->name() : QString());
    return parts.join(QLatin1Char(';'));
}

QStringList streamLogSecrets(const AppSettings &s)
{
    QStringList secrets;
    if (!s.stream.streamKey.isEmpty())
        secrets << s.stream.streamKey;
    for (const StreamDestination &d : s.stream.destinations)
        if (!d.streamKey.isEmpty() && !secrets.contains(d.streamKey))
            secrets << d.streamKey;
    return secrets;
}

qint64 streamMonoMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

QString destinationSlug(const QString &name)
{
    return cleanStreamDestinationId(name);
}

} // namespace

AppController::AppController(QObject *parent)
    : QObject(parent)
    , m_store()
    , m_settings(AppSettings::defaults())
{
    m_recordingVideo = new VideoSettingsObject(&m_settings.recordingVideo, &m_caps,
                                               [this]() { markDirty(); }, this);
    m_streamingVideo = new VideoSettingsObject(&m_settings.streamingVideo, &m_caps,
                                               [this]() { markDirty(); }, this);
    m_vrVideo = new VideoSettingsObject(&m_settings.vr.video, &m_caps, [this]() { markDirty(); },
                                        this);
    m_recordingAudio = new AudioProfileObject(&m_settings.recordingAudio, true,
                                              [this]() { markDirty(); }, this);
    m_streamingAudio = new AudioProfileObject(&m_settings.streamingAudio, false,
                                              [this]() { markDirty(); }, this);
    m_stream = new StreamSettingsObject(&m_settings.stream, [this]() { markDirty(); }, this);
    m_vr = new VrSettingsObject(&m_settings.vr, [this]() { markDirty(); emit vrStatusChanged(); }, this);
    m_general = new GeneralSettingsObject(&m_settings, m_store.path(), [this]() { markDirty(); },
                                         this);
    m_audioApps = new AudioAppModel(&m_settings.recordingAudio, &m_settings.streamingAudio,
                                    &m_audio, [this]() { markDirty(); }, this);
    m_recordings = new RecordingModel(this);
    m_recordings->setSettings(&m_settings);
    m_logs = new LogModel(this);

    m_saveTimer.setSingleShot(true);
    m_saveTimer.setInterval(400);
    connect(&m_saveTimer, &QTimer::timeout, this, [this]() { saveNow(); });

    m_tickTimer.setInterval(100);
    connect(&m_tickTimer, &QTimer::timeout, this, [this]() { tick(); });

    m_gameTimer.setInterval(2500);
    connect(&m_gameTimer, &QTimer::timeout, this, [this]() { refreshRunningApplications(false); });
    m_optimizationTimer.setInterval(1000);
    connect(&m_optimizationTimer, &QTimer::timeout, this, [this]() {
        applyPendingProfileIfIdle();
        runAutoOptimization();
    });

    m_streamReconnectTimer.setSingleShot(true);
    connect(&m_streamReconnectTimer, &QTimer::timeout, this, [this]() {
        if (m_streamReconnecting && !m_streamUserStopping)
            startStreamingAttempt(true);
    });

    m_messageTimer.setSingleShot(true);
    m_messageTimer.setInterval(6000);
    connect(&m_messageTimer, &QTimer::timeout, this, [this]() {
        m_message.clear();
        emit messageChanged();
    });

    m_approvalTimer.setSingleShot(true);
    m_approvalTimer.setInterval(110000);
    connect(&m_approvalTimer, &QTimer::timeout, this, [this]() {
        if (!m_approvalId.isEmpty())
            resolveApproval(m_approvalId, false);
    });

    m_audioRefreshTimer.setInterval(2500);
    connect(&m_audioRefreshTimer, &QTimer::timeout, this, [this]() { m_audio.refreshNow(); });

    connect(&m_capture, &CaptureEngine::started, this, [this]() { onCaptureStarted(); });
    connect(&m_capture, &CaptureEngine::failed, this,
            [this](const QString &message) { onCaptureFailed(message); });
    connect(&m_capture, &CaptureEngine::stopped, this, [this]() {
        emit captureChanged();
        // A start request may arrive while the previous source is still stopping.
        // Keep it pending until the engine is idle, then open the new source.
        if ((m_pendingRecord || m_pendingStream) && !m_capture.busy() && !m_capture.running())
            ensureCapture();
    });
    connect(&m_capture, &CaptureEngine::sourceSelected, this, [this](const QString &token) {
        if (m_requestedKind == CaptureKind::VrMirror) {
            m_settings.vr.mirror.restoreToken = token;
            m_settings.vr.mirror.kind = CaptureKind::VrMirror;
            if (m_settings.vr.mirror.label.isEmpty()
                || m_settings.vr.mirror.label == QStringLiteral("VR mirror"))
                m_settings.vr.mirror.label = QStringLiteral("VR mirror window");
            m_settings.vr.enabled = true;
            m_settings.vr.sourceConfigured = true;
            emit vrStatusChanged();
        } else {
            m_settings.recordingSource.restoreToken = token;
            m_settings.recordingSource.kind = m_requestedKind;
            m_settings.recordingSource.label = kindLabel(m_requestedKind);
        }
        markDirty();
        emit captureChanged();
    });

    connect(&m_audio, &AudioEngine::nodesChanged, this, [this]() { onAudioNodesChanged(); });
    connect(&m_audio, &AudioEngine::errorOccurred, this,
            [this](const QString &message) { showMessage(message, QStringLiteral("error")); });
    connect(&m_vrManager, &VrManager::changed, this, [this]() {
        syncAudioProfiles();
        emit devicesChanged();
        onVrWindowsChanged();
        if (!m_settings.gameAssignments.isEmpty())
            refreshRunningApplications(true);
    });
    connect(&m_vrManager, &VrManager::headsetChanged, this,
            [this](bool connected) { onVrHeadsetChanged(connected); });
    connect(&m_vrManager, &VrManager::sessionChanged, this,
            [this](bool running) { onVrSessionChanged(running); });
    connect(&m_vrManager, &VrManager::appStarted, this,
            [this](const QString &name, int pid) { onVrAppStarted(name, pid); });
    connect(&m_vrManager, &VrManager::appStopped, this,
            [this](const QString &name, int pid) { onVrAppStopped(name, pid); });
    connect(&m_vrManager, &VrManager::windowsChanged, this, [this]() { onVrWindowsChanged(); });
}

AppController::~AppController()
{
    if (m_recorder) {
        m_recorder->stop();
        m_recorder = nullptr;
    }
    if (m_streamer) {
        m_streamer->stop();
        m_streamer = nullptr;
    }
    m_capture.stop();
    m_audio.stop();
    // Do not leave the capture-exclusion script loaded in KWin after a clean quit.
    KWinCaptureRule::cleanup();
}

void AppController::init()
{
    loadSettings();
    migrateOverlayDisplay();
    if (!m_displaySignalsConnected) {
        const QString kscreenDir = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
                                   + QStringLiteral("/kscreen");
        if (QFileInfo::exists(kscreenDir))
            m_screenConfigWatcher.addPath(kscreenDir);
        const QString kwinConfig = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation)
                                   + QStringLiteral("/kwinoutputconfig.json");
        if (QFileInfo::exists(kwinConfig))
            m_screenConfigWatcher.addPath(kwinConfig);
        connect(&m_screenConfigWatcher, &QFileSystemWatcher::directoryChanged, this, [this]() {
            QTimer::singleShot(250, this, &AppController::onDisplaysChanged);
        });
        connect(&m_screenConfigWatcher, &QFileSystemWatcher::fileChanged, this, [this]() {
            QTimer::singleShot(250, this, &AppController::onDisplaysChanged);
        });
        connect(qGuiApp, &QGuiApplication::screenAdded, this, [this](QScreen *screen) {
            connectDisplaySignals(screen);
            QTimer::singleShot(0, this, &AppController::onDisplaysChanged);
        });
        connect(qGuiApp, &QGuiApplication::screenRemoved, this, [this](QScreen *) {
            QTimer::singleShot(0, this, &AppController::onDisplaysChanged);
        });
        connect(qGuiApp, &QGuiApplication::primaryScreenChanged, this, [this](QScreen *) {
            QTimer::singleShot(0, this, &AppController::onDisplaysChanged);
        });
        for (QScreen *screen : QGuiApplication::screens())
            connectDisplaySignals(screen);
        m_displaySignalsConnected = true;
    }
    m_displayTimer.setInterval(3000);
    connect(&m_displayTimer, &QTimer::timeout, this, [this]() {
        const QString previousPrimary = m_primaryConnector;
        refreshPrimaryDisplay();
        if (screenSignature() != m_displaySignature || m_primaryConnector != previousPrimary)
            onDisplaysChanged();
    });
    m_displayTimer.start();
    refreshPrimaryDisplay();
    onDisplaysChanged();

    m_shortcuts = new GlobalShortcuts(this);
    connect(m_shortcuts, &GlobalShortcuts::activated, this, [this](const QString &id) {
        if (id == QStringLiteral("toggle_overlay"))
            toggleOverlay();
        else if (id == QStringLiteral("toggle_recording"))
            toggleRecording();
        else if (id == QStringLiteral("toggle_streaming"))
            toggleStreaming();
        else if (id == QStringLiteral("screenshot"))
            takeScreenshot();
        else if (id == QStringLiteral("toggle_replay"))
            showMessage(replayStatusText(), QStringLiteral("info"));
    });
    QString shortcutError;
    m_shortcuts->init(&shortcutError);
    if (!shortcutError.isEmpty())
        logWarn(QStringLiteral("overlay"), shortcutError);
    QString applyError;
    if (m_shortcuts->available() && !m_shortcuts->apply(m_settings.overlay, &applyError))
        logWarn(QStringLiteral("overlay"), applyError);

    m_monitor.start();
    connect(&m_monitor, &SystemMonitor::updated, this, [this]() { refreshOutputAssessment(); });
    syncAudioProfiles();
    m_audio.start();
    m_audio.refreshNow();
    syncAudioProfiles();
    m_vrManager.refresh();
    refreshRunningApplications(true);
    refreshRecovery();
    m_tickTimer.start();
    m_audioRefreshTimer.start();
    m_gameTimer.start();
    m_optimizationTimer.start();
    refreshRecordings();
    if (!m_headless || qEnvironmentVariableIsSet("NEBULA_TEST_OVERLAY_IPC"))
        startOverlayIpc();

    QtConcurrent::run([this]() {
        HardwareCaps caps = HardwareCaps::detect();
        QMetaObject::invokeMethod(
            this,
            [this, caps]() {
                m_caps = caps;
                m_capsReady = true;
                m_capsMap.insert(QStringLiteral("gpu"), m_caps.gpuName);
                m_capsMap.insert(QStringLiteral("driver"), m_caps.driverVersion);
                m_capsMap.insert(QStringLiteral("summary"), m_caps.summary());
                m_capsMap.insert(QStringLiteral("note"), m_caps.note);
                m_capsMap.insert(QStringLiteral("h264"), m_caps.nvencH264);
                m_capsMap.insert(QStringLiteral("hevc"), m_caps.nvencHevc);
                m_capsMap.insert(QStringLiteral("tenbit"), m_caps.nvencHevc10);
                m_capsMap.insert(QStringLiteral("hevc_4k120"), m_caps.nvencHevc4k120);
                m_capsMap.insert(QStringLiteral("x264"), m_caps.x264);
                m_capsMap.insert(QStringLiteral("x265"), m_caps.x265);
                m_capsMap.insert(QStringLiteral("x265_tenbit"), m_caps.x265TenBit);
                m_capsMap.insert(QStringLiteral("h264_max_width"), 4096);
                m_capsMap.insert(QStringLiteral("hevc_max_width"), 8192);
                m_capsMap.insert(QStringLiteral("max_height"), 4320);
                m_capsMap.insert(QStringLiteral("max_fps"), 240);
                m_capsMap.insert(QStringLiteral("fps_options"), QVariantList{24, 30, 60, 90, 120});
                m_capsMap.insert(QStringLiteral("scaling"),
                                 QVariantList{"nearest", "bilinear", "bicubic", "lanczos"});
                m_capsMap.insert(QStringLiteral("quality_presets"),
                                 QVariantList{"small", "balanced", "high", "maximum"});
                m_capsMap.insert(QStringLiteral("rate_control"),
                                 QVariantList{"quality", "cbr", "vbr"});
                m_capsMap.insert(QStringLiteral("portal"),
                                 QDBusConnection::sessionBus().interface()->isServiceRegistered(
                                     QStringLiteral("org.freedesktop.portal.Desktop")).value());
                m_capsMap.insert(QStringLiteral("config"), m_store.path());
                m_capsMap.insert(QStringLiteral("log"), logFilePath());
                m_capsMap.insert(QStringLiteral("audio"), m_audio.capturedChannelCount());
                m_recordingVideo->refreshDerived();
                m_streamingVideo->refreshDerived();
                m_vrVideo->refreshDerived();
                refreshOutputAssessment();
                emit profilesChanged();
                emit optimizationChanged();
                emit capsChanged();
                emit stateChanged();
            },
            Qt::QueuedConnection);
    });
}

void AppController::registerImageProviders(QQmlEngine *engine)
{
    engine->addImageProvider(QStringLiteral("preview"), new PreviewProvider(&m_capture));
    engine->addImageProvider(QStringLiteral("thumb"), new ThumbnailProvider(m_recordings));
    engine->addImageProvider(QStringLiteral("appicon"), new AppIconProvider());
}

void AppController::loadSettings()
{
    QString error;
    if (!m_store.load(&error) && !error.isEmpty())
        logWarn(QStringLiteral("settings"), error);
    m_settings = m_store.settings();
    m_settings.sanitize();
    migrateLegacyProfiles();
    setLogSecrets(streamLogSecrets(m_settings));
    m_recordingVideo->refreshDerived();
    m_streamingVideo->refreshDerived();
    m_vrVideo->refreshDerived();
    m_recordingAudio->refreshDerived();
    m_streamingAudio->refreshDerived();
    m_stream->refreshDerived();
    m_vr->refreshDerived();
    m_general->refreshDerived();
    refreshOutputAssessment();
    emit vrStatusChanged();
}

void AppController::markDirty()
{
    m_saveTimer.start();
    syncAudioProfiles();
    m_general->refreshDerived();
    if (m_recordings->directory() != m_settings.recordingsDir)
        refreshRecordings();
    refreshOutputAssessment();
    emit stateChanged();
    emit vrStatusChanged();
}

void AppController::syncAudioProfiles()
{
    m_audio.setProfiles(effectiveAudioProfile(m_settings.recordingAudio, true),
                        effectiveAudioProfile(m_settings.streamingAudio, false));
}

void AppController::saveNow()
{
    m_saveTimer.stop();
    m_settings.sanitize();
    m_recordingVideo->refreshDerived();
    m_streamingVideo->refreshDerived();
    m_vrVideo->refreshDerived();
    m_recordingAudio->refreshDerived();
    m_streamingAudio->refreshDerived();
    m_stream->refreshDerived();
    m_vr->refreshDerived();
    m_general->refreshDerived();
    setLogSecrets(streamLogSecrets(m_settings));
    m_store.setSettings(m_settings);
    QString error;
    if (!m_store.save(&error))
        showMessage(error, QStringLiteral("error"));
    syncAudioProfiles();
    refreshOutputAssessment();
    emit stateChanged();
}

void AppController::showMessage(const QString &text, const QString &kind)
{
    m_message = text;
    m_messageKind = kind;
    emit messageChanged();
    if (kind != QStringLiteral("error"))
        m_messageTimer.start();
    else
        m_messageTimer.stop();
}

void AppController::dismissMessage()
{
    m_message.clear();
    emit messageChanged();
}

void AppController::requestUserApproval(const QString &action, const QString &detail,
                                        std::function<void(bool)> callback)
{
    if (!m_approvalId.isEmpty()) {
        if (callback)
            callback(false);
        return;
    }
    static quint64 sequence = 0;
    m_approvalId = QStringLiteral("approval-%1").arg(++sequence);
    m_approvalAction = action;
    m_approvalDetail = detail;
    m_approvalCallback = std::move(callback);
    m_approvalTimer.start();
    emit approvalChanged();
}

bool AppController::requestUserApprovalBlocking(const QString &action, const QString &detail,
                                                int timeoutMs)
{
    if (!m_approvalId.isEmpty())
        return false;
    QEventLoop loop;
    bool result = false;
    QTimer timer;
    timer.setSingleShot(true);
    connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    requestUserApproval(action, detail, [&loop, &result](bool approved) {
        result = approved;
        loop.quit();
    });
    timer.start(qMax(1, timeoutMs));
    loop.exec();
    if (!m_approvalId.isEmpty())
        resolveApproval(m_approvalId, false);
    return result;
}

void AppController::resolveApproval(const QString &id, bool approved)
{
    if (m_approvalId.isEmpty() || id != m_approvalId)
        return;
    m_approvalTimer.stop();
    auto callback = std::move(m_approvalCallback);
    m_approvalId.clear();
    m_approvalAction.clear();
    m_approvalDetail.clear();
    emit approvalChanged();
    if (callback)
        callback(approved);
}

QString AppController::formatBytes(qint64 bytes) const
{
    return humanBytes(bytes);
}

bool AppController::vrModeActive() const
{
    if (!m_settings.vr.enabled)
        return false;
    if (m_settings.vr.captureMode != QStringLiteral("mirror"))
        return false;
    if (m_settings.vr.sourceConfigured)
        return true;
    if (m_settings.vr.autoSwitch && m_vrManager.vrActive())
        return true;
    // A saved portal grant is a deliberate VR source choice even when the
    // headset is temporarily offline.
    return !m_settings.vr.mirror.restoreToken.isEmpty();
}

const VideoSettings &AppController::activeRecordingVideo() const
{
    return vrModeActive() ? m_settings.vr.video : m_settings.recordingVideo;
}

SourceSettings AppController::activeSource() const
{
    if (vrModeActive())
        return m_settings.vr.mirror;
    return m_settings.recordingSource;
}

QString AppController::recordingProfileLabel() const
{
    const VideoSettings &v = activeRecordingVideo();
    return QStringLiteral("%1 · %2 FPS · %3")
        .arg(vrModeActive() ? QStringLiteral("VR") : QStringLiteral("Desktop"))
        .arg(v.fps)
        .arg(codecName(v.codec));
}

QString AppController::captureLabel() const
{
    if (m_capture.busy() && !m_capture.running())
        return QStringLiteral("Waiting for permission…");
    if (!m_capture.running())
        return QStringLiteral("No capture source");
    return activeSource().label.isEmpty() ? kindLabel(activeSource().kind) : activeSource().label;
}

int AppController::captureWidth() const
{
    const QSize size = m_capture.capturedSize();
    return size.isValid() ? size.width() : 0;
}

int AppController::captureHeight() const
{
    const QSize size = m_capture.capturedSize();
    return size.isValid() ? size.height() : 0;
}

QString AppController::captureDetail() const
{
    if (m_capture.running()) {
        const QSize size = m_capture.capturedSize();
        QString detail = m_capture.info();
        if (size.isValid() && !detail.contains(QLatin1Char('x')))
            detail = QStringLiteral("%1x%2").arg(size.width()).arg(size.height());
        if (m_capture.capturedFps() > 1)
            detail += QStringLiteral(" · %1 fps").arg(int(m_capture.capturedFps()));
        return detail;
    }
    if (m_capture.busy())
        return QStringLiteral("Confirm the screen sharing dialog from KDE Plasma.");
    return QStringLiteral("Choose what to record on the Sources page.");
}

QString AppController::sourceKindLabel() const
{
    return kindLabel(activeSource().kind);
}

QString AppController::layoutWarning() const
{
    if (m_capture.running()) {
        const QSize captured = m_capture.capturedSize();
        const QSize target(activeRecordingVideo().width, activeRecordingVideo().height);
        if (captured.isValid() && target.width() > captured.width() + 2)
            return QStringLiteral("The capture is smaller than the output. The picture is scaled up.");
        const double sourceFps = m_capture.capturedFps();
        const int targetFps = activeRecordingVideo().fps;
        if (sourceFps > 1 && targetFps > sourceFps + 1)
            return QStringLiteral("The capture runs at %1 FPS. The requested %2 FPS repeats frames.")
                .arg(int(sourceFps))
                .arg(targetFps);
    }
    return {};
}

QString AppController::engineSummary() const
{
    if (!m_capsReady)
        return QStringLiteral("Detecting encoders…");
    QStringList parts;
    if (m_caps.nvencHevc)
        parts << (m_caps.nvencHevc10 ? QStringLiteral("NVENC HEVC 10-bit")
                                     : QStringLiteral("NVENC HEVC"));
    if (m_caps.nvencH264)
        parts << QStringLiteral("NVENC H.264");
    if (parts.isEmpty())
        parts << (m_caps.x265 ? QStringLiteral("CPU x265") : QStringLiteral("CPU x264"));
    return parts.join(QStringLiteral(" · "));
}

QString AppController::previewSource() const
{
    if (!m_capture.running())
        return {};
    return QStringLiteral("image://preview/%1").arg(m_previewToken);
}

bool AppController::ensureCapture()
{
    int width = 1920, height = 1080, fps = 60;
    captureTarget(&width, &height, &fps);
    const bool cursor = activeRecordingVideo().recordCursor;
    if (m_capture.running()) {
        const bool mismatch = m_captureRequestedWidth > 0
                              && (m_captureRequestedWidth != width
                                  || m_captureRequestedHeight != height
                                  || m_captureRequestedFps != fps
                                  || m_captureRequestedCursor != cursor);
        // With no active output the shared capture may be recycled to the new
        // target (for example after a setting change between runs). While an
        // output is running the capture stays untouched and the new output
        // reports the mismatch instead of silently lowering its quality.
        if (mismatch && !m_recorder && !m_streamer) {
            m_capture.stop();
            return true;
        }
        return true;
    }
    if (m_capture.busy()) {
        emit captureChanged();
        return true;
    }
    const SourceSettings source = activeSource();
    m_requestedKind = source.kind;
    m_previousKind = m_settings.recordingSource.kind;
    QString error;
    if (!m_capture.start(source, width, height, fps, cursor)) {
        showMessage(error.isEmpty() ? QStringLiteral("The capture source could not start.")
                                    : error,
                    QStringLiteral("error"));
        return false;
    }
    m_captureRequestedWidth = width;
    m_captureRequestedHeight = height;
    m_captureRequestedFps = fps;
    m_captureRequestedCursor = cursor;
    m_settings.recordingSource.kind = source.kind;
    emit captureChanged();
    emit stateChanged();
    return true;
}

void AppController::captureTarget(int *width, int *height, int *fps) const
{
    const VideoSettings &rec = activeRecordingVideo();
    const VideoSettings &stream = m_settings.streamingVideo;
    if (width)
        *width = std::max(rec.width, stream.width);
    if (height)
        *height = std::max(rec.height, stream.height);
    if (fps)
        *fps = std::max(rec.fps, stream.fps);
}

void AppController::onCaptureStarted()
{
    emit captureChanged();
    emit stateChanged();
    if (m_pendingScreenshot)
        QTimer::singleShot(260, this, [this]() { saveScreenshotNow(); });
    if (m_pendingRecord) {
        m_pendingRecord = false;
        startRecorderInternal();
    } else if (m_vrResumeRecording && !m_recorder && !m_pendingRecord) {
        m_vrResumeRecording = false;
        startRecording();
    }
    if (m_pendingStream) {
        m_pendingStream = false;
        startStreamerInternal();
    } else if (m_vrResumeStreaming && !m_streamer && !m_pendingStream) {
        m_vrResumeStreaming = false;
        startStreaming();
    }
}

void AppController::onCaptureFailed(const QString &message)
{
    const bool streamAffected = m_pendingStream || m_streamer || m_streamReconnecting;
    const bool recordAffected = m_pendingRecord || m_recorder;
    const QString why = redactStreamText(QStringLiteral("Capture source failed: %1").arg(message));
    m_pendingRecord = false;
    m_pendingStream = false;
    m_pendingScreenshot = false;
    m_screenshotAttempts = 0;
    if (vrModeActive() && m_settings.vr.captureMode == QStringLiteral("mirror")) {
        if (recordAffected)
            m_vrResumeRecording = true;
        if (streamAffected)
            m_vrResumeStreaming = true;
        if (m_vrResumeRecording || m_vrResumeStreaming)
            m_vrCaptureLost = true;
        else if (!recordAffected && !streamAffected) {
            m_vrResumePreview = true;
            m_vrCaptureLost = true;
        }
    }
    m_settings.recordingSource.kind = m_previousKind;
    if (recordAffected) {
        m_recordingError = why;
        m_recordingErrorKind = QStringLiteral("capture");
        recordRecordingError(why, QStringLiteral("capture"));
        if (m_recorder) {
            m_stoppingRecording = true;
            m_recorder->stop();
            m_stoppingRecording = false;
        }
    }
    if (streamAffected) {
        m_streamReconnectTimer.stop();
        m_streamReconnecting = false;
        if (m_streamer) {
            m_streamUserStopping = true;
            m_streamer->stop();
            m_streamUserStopping = false;
        }
        m_streamState = QStringLiteral("Error");
        m_streamError = why;
        m_streamErrorKind = QStringLiteral("capture");
        recordStreamError(m_streamError, m_streamErrorKind);
    }
    showMessage(why, QStringLiteral("error"));
    refreshOutputAssessment();
    emit captureChanged();
    emit stateChanged();
    emit statsChanged();
    if (m_vrCaptureLost)
        QTimer::singleShot(2000, this, [this]() { triggerVrRecovery(); });
}

void AppController::startPreview()
{
    if (m_capture.running() || m_capture.busy())
        return;
    ensureCapture();
}

void AppController::stopPreview()
{
    if (m_recorder || m_streamer)
        return;
    m_capture.stop();
    emit captureChanged();
}

void AppController::applySettings(const AppSettings &settings)
{
    const bool sourceChanged = !(settings.recordingSource == m_settings.recordingSource);
    const bool dirChanged = settings.recordingsDir != m_settings.recordingsDir;
    m_settings = settings;
    m_settings.sanitize();
    setLogSecrets(streamLogSecrets(m_settings));
    m_recordingVideo->refreshDerived();
    m_streamingVideo->refreshDerived();
    m_vrVideo->refreshDerived();
    m_recordingAudio->refreshDerived();
    m_streamingAudio->refreshDerived();
    m_stream->refreshDerived();
    m_vr->refreshDerived();
    m_general->refreshDerived();
    // Apply the new audio profiles to the live engine immediately so routing,
    // mutes, volumes and processing changes take effect without restarting a
    // recording or stream. The model also rebuilds to show saved offline apps.
    syncAudioProfiles();
    m_audioApps->refresh();
    if (sourceChanged && !m_recorder && !m_streamer && (m_capture.running() || m_capture.busy()))
        m_capture.stop();
    saveNow();
    if (dirChanged)
        refreshRecordings();
    emit captureChanged();
    emit stateChanged();
    emit vrStatusChanged();
}

QVariantList AppController::videoPresets() const
{
    QVariantList list;
    auto add = [&list](const VideoPreset &p) {
        QVariantMap m;
        m[QStringLiteral("id")] = p.id;
        m[QStringLiteral("name")] = p.name;
        m[QStringLiteral("builtin")] = p.builtin;
        m[QStringLiteral("note")] = p.note;
        m[QStringLiteral("width")] = p.video.width;
        m[QStringLiteral("height")] = p.video.height;
        m[QStringLiteral("fps")] = p.video.fps;
        m[QStringLiteral("codec")] = codecName(p.video.codec);
        m[QStringLiteral("mode")] = bitrateModeName(p.video.mode);
        m[QStringLiteral("quality")] = qualityName(p.video.quality);
        m[QStringLiteral("tenBit")] = p.video.tenBit;
        list.append(m);
    };
    for (const VideoPreset &p : builtInVideoPresets())
        add(p);
    for (const VideoPreset &p : m_settings.customPresets)
        add(p);
    return list;
}

void AppController::applyVideoPreset(const QString &id)
{
    const VideoPreset *preset = findVideoPreset(m_settings.customPresets, id);
    if (!preset) {
        showMessage(QStringLiteral("Preset not found: %1").arg(id), QStringLiteral("error"));
        return;
    }
    VideoSettings v = preset->video;
    if (v.fps >= 120 && v.width >= 3840 && (!m_capsReady || !m_caps.nvencHevc4k120)) {
        showMessage(QStringLiteral("4K 120 FPS needs NVENC HEVC. This machine cannot encode it."),
                    QStringLiteral("error"));
        return;
    }
    QStringList notes;
    if (v.codec == Codec::HEVC && m_capsReady && !m_caps.hardwareAvailable(Codec::HEVC)
        && !m_caps.x265) {
        v.codec = Codec::H264;
        v.tenBit = false;
        v.colorFormat.clear();
        notes << QStringLiteral("HEVC is not available; the preset uses H.264.");
    }
    if (v.tenBit && m_capsReady && !m_caps.tenBitAvailable(Codec::HEVC)) {
        v.tenBit = false;
        v.colorFormat.clear();
        notes << QStringLiteral("10-bit is not available; the preset uses 8-bit.");
    }
    m_settings.recordingVideo = v;
    m_recordingVideo->refreshDerived();
    markDirty();
    emit presetsChanged();
    if (!notes.isEmpty())
        showMessage(notes.join(QLatin1Char(' ')), QStringLiteral("warning"));
    else
        showMessage(QStringLiteral("Preset applied: %1. It takes effect at the next recording start.")
                        .arg(preset->name),
                    QStringLiteral("success"));
}

void AppController::saveVideoPreset(const QString &nameIn)
{
    const QString name = nameIn.trimmed();
    if (name.isEmpty()) {
        showMessage(QStringLiteral("Enter a preset name."), QStringLiteral("error"));
        return;
    }
    for (const VideoPreset &p : builtInVideoPresets()) {
        if (p.name.compare(name, Qt::CaseInsensitive) == 0) {
            showMessage(QStringLiteral("That is a built-in preset. Choose another name."),
                        QStringLiteral("error"));
            return;
        }
    }
    QString id = QStringLiteral("custom-")
                 + name.toLower().replace(QRegularExpression(QStringLiteral("[^a-z0-9]+")),
                                          QStringLiteral("-"));
    bool replaced = false;
    for (VideoPreset &p : m_settings.customPresets) {
        if (p.name.compare(name, Qt::CaseInsensitive) == 0) {
            p.video = m_settings.recordingVideo;
            p.name = name;
            replaced = true;
            break;
        }
    }
    if (!replaced) {
        VideoPreset p;
        p.id = id;
        p.name = name;
        p.builtin = false;
        p.note = QStringLiteral("Saved by the user.");
        p.video = m_settings.recordingVideo;
        m_settings.customPresets.append(p);
    }
    markDirty();
    saveNow();
    emit presetsChanged();
    showMessage(replaced ? QStringLiteral("Preset updated: %1").arg(name)
                         : QStringLiteral("Preset saved: %1").arg(name),
                QStringLiteral("success"));
}

void AppController::deleteVideoPreset(const QString &id)
{
    for (int i = 0; i < m_settings.customPresets.size(); ++i) {
        if (m_settings.customPresets.at(i).id == id) {
            const QString name = m_settings.customPresets.at(i).name;
            m_settings.customPresets.removeAt(i);
            markDirty();
            saveNow();
            emit presetsChanged();
            showMessage(QStringLiteral("Preset deleted: %1").arg(name), QStringLiteral("info"));
            return;
        }
    }
    showMessage(QStringLiteral("Built-in presets cannot be deleted. Save a copy and edit that."),
                QStringLiteral("error"));
}

qint64 AppController::diskFreeBytes() const
{
    const QStorageInfo storage(m_settings.recordingsDir);
    return storage.isValid() ? storage.bytesAvailable() : -1;
}

QString AppController::diskFreeText() const
{
    const qint64 free = diskFreeBytes();
    return free < 0 ? QStringLiteral("unknown") : humanBytes(free);
}

QString AppController::diskTotalText() const
{
    const QStorageInfo storage(m_settings.recordingsDir);
    return storage.isValid() ? humanBytes(storage.bytesTotal()) : QStringLiteral("unknown");
}

bool AppController::storageLow() const
{
    const qint64 free = diskFreeBytes();
    return free >= 0 && free < qint64(m_settings.lowSpaceWarningGb) * 1024 * 1024 * 1024;
}

QString AppController::storageWarning() const
{
    if (!storageLow())
        return {};
    return QStringLiteral("Low storage: %1 free. The warning starts below %2 GB.")
        .arg(diskFreeText())
        .arg(m_settings.lowSpaceWarningGb);
}

QString AppController::recordingSizeEstimate() const
{
    const qint64 bytes = BitratePlanner::estimate(m_settings.recordingVideo, 192, 1).bytesPerHour;
    return humanBytes(bytes) + QStringLiteral(" per hour");
}

bool AppController::setSourceSettings(const SourceSettings &settings, QString *error)
{
    if (m_recorder || m_streamer) {
        if (error)
            *error = QStringLiteral("Stop recording and streaming before changing the source.");
        return false;
    }
    if (m_capture.running() || m_capture.busy())
        m_capture.stop();
    m_settings.recordingSource = settings;
    if (settings.label.isEmpty())
        m_settings.recordingSource.label = kindLabel(settings.kind);
    markDirty();
    saveNow();
    emit captureChanged();
    return true;
}

MediaSession::Stats AppController::recordingStats() const
{
    return m_recorder ? m_recorder->stats() : MediaSession::Stats{};
}

MediaSession::Stats AppController::streamStats() const
{
    return m_streamer ? m_streamer->stats() : MediaSession::Stats{};
}

bool AppController::pauseRecording()
{
    if (!m_recorder)
        return false;
    const bool ok = m_recorder->pause();
    if (ok) {
        emit statsChanged();
        emit stateChanged();
    }
    return ok;
}

bool AppController::resumeRecording()
{
    if (!m_recorder)
        return false;
    const bool ok = m_recorder->resume();
    if (ok) {
        emit statsChanged();
        emit stateChanged();
    }
    return ok;
}

bool AppController::recordingPaused() const
{
    return m_recorder && m_recorder->isPaused();
}

namespace {

bool sameStatIdentity(const struct stat &a, const struct stat &b)
{
    return a.st_dev == b.st_dev && a.st_ino == b.st_ino && a.st_size == b.st_size
           && a.st_mtim.tv_sec == b.st_mtim.tv_sec && a.st_mtim.tv_nsec == b.st_mtim.tv_nsec;
}

bool activeRecorderMatches(AppController *app, MediaSession *recorder, const QString &canonical)
{
    Q_UNUSED(app);
    if (!recorder) {
        return false;
    }
    const QString active = recorder->outputPath();
    if (active.isEmpty()) {
        return false;
    }
    if (QFileInfo(active).absoluteFilePath() == canonical)
        return true;
    const QString activeCanonical = QFileInfo(active).canonicalFilePath();
    if (!activeCanonical.isEmpty() && activeCanonical == canonical)
        return true;
    struct stat a {};
    struct stat b {};
    if (::stat(QFile::encodeName(active).constData(), &a) == 0
        && ::stat(QFile::encodeName(canonical).constData(), &b) == 0
        && a.st_dev == b.st_dev && a.st_ino == b.st_ino)
        return true;
    return false;
}

int renameNoReplace(int dirfd, const QByteArray &oldName, const QByteArray &newName)
{
#ifdef SYS_renameat2
    if (::syscall(SYS_renameat2, dirfd, oldName.constData(), dirfd, newName.constData(), 1u) == 0)
        return 0;
    if (errno != ENOSYS && errno != EINVAL)
        return -1;
#endif
    struct stat st {};
    if (::fstatat(dirfd, newName.constData(), &st, AT_SYMLINK_NOFOLLOW) == 0) {
        errno = EEXIST;
        return -1;
    }
    if (errno != ENOENT)
        return -1;
    return ::renameat(dirfd, oldName.constData(), dirfd, newName.constData());
}

} // namespace

bool AppController::recordingEligibility(const QString &path, QJsonObject *details,
                                         QString *error) const
{
    const QString root = QFileInfo(m_settings.recordingsDir).canonicalFilePath();
    QString name;
    if (!isContainedRecordingFile(root, path, &name, error))
        return false;
    const QString canonical = root + QLatin1Char('/') + name;
    const bool active = activeRecorderMatches(const_cast<AppController *>(this), m_recorder,
                                              canonical);
    const RecordingIdentity identity = inspectRecordingIdentity(canonical, m_settings);
    QString reason = identity.reason;
    if (active)
        reason = QStringLiteral("The recording is currently active. Stop it before deleting or renaming it.");
    if (details) {
        QJsonObject o;
        o.insert(QStringLiteral("path"), canonical);
        o.insert(QStringLiteral("name"), name);
        o.insert(QStringLiteral("eligible"), identity.deletionEligible && !active);
        o.insert(QStringLiteral("recognized"), identity.recognized);
        o.insert(QStringLiteral("nebula_recording"), identity.hasNebulaMarker);
        o.insert(QStringLiteral("legacy_recording"), identity.legacy);
        o.insert(QStringLiteral("has_journal"), identity.hasJournal);
        o.insert(QStringLiteral("valid_media"), identity.validMedia);
        o.insert(QStringLiteral("active"), active);
        o.insert(QStringLiteral("width"), identity.media.width);
        o.insert(QStringLiteral("height"), identity.media.height);
        o.insert(QStringLiteral("video_codec"), identity.media.videoCodec);
        o.insert(QStringLiteral("audio_streams"), identity.media.audioStreams);
        if (!reason.isEmpty())
            o.insert(QStringLiteral("reason"), reason);
        *details = o;
    }
    if (error)
        error->clear();
    return true;
}

bool AppController::renameRecordingFile(const QString &path, const QString &newName, QString *error)
{
    const QString root = QFileInfo(m_settings.recordingsDir).canonicalFilePath();
    QString oldName;
    if (!isContainedRecordingFile(root, path, &oldName, error)) {
        if (error && error->isEmpty())
            *error = QStringLiteral("The recording is not inside the recordings folder.");
        return false;
    }
    const QString oldCanonical = root + QLatin1Char('/') + oldName;
    if (activeRecorderMatches(this, m_recorder, oldCanonical)) {
        if (error)
            *error = QStringLiteral("Stop the recording before renaming it.");
        return false;
    }
    const RecordingIdentity identity = inspectRecordingIdentity(oldCanonical, m_settings);
    if (!identity.recognized) {
        if (error)
            *error = identity.reason.isEmpty() ? QStringLiteral("The file is not a recognized Nebula recording.")
                                               : identity.reason;
        return false;
    }
    QString base = newName.trimmed();
    if (base.isEmpty() || base == QLatin1String(".") || base == QLatin1String("..")
        || base.contains(QLatin1Char('/')) || base.contains(QLatin1Char('\\'))
        || base.contains(QChar(0)) || base.contains(QStringLiteral(".."))) {
        if (error)
            *error = QStringLiteral("Enter a simple file name without folders or traversal.");
        return false;
    }
    if (base.endsWith(QStringLiteral(".mkv"), Qt::CaseInsensitive))
        base.chop(4);
    if (base.endsWith(QStringLiteral(".mp4"), Qt::CaseInsensitive))
        base.chop(4);
    base = base.trimmed();
    if (base.isEmpty() || base == QLatin1String(".") || base == QLatin1String("..")) {
        if (error)
            *error = QStringLiteral("Enter a new file name.");
        return false;
    }
    const QString suffix = QFileInfo(oldName).suffix().toLower();
    if (suffix != QStringLiteral("mkv") && suffix != QStringLiteral("mp4")) {
        if (error)
            *error = QStringLiteral("The recording has an unsupported container.");
        return false;
    }
    const QString targetName = base + QLatin1Char('.') + suffix;
    const int rootFd = ::open(QFile::encodeName(root).constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (rootFd < 0) {
        if (error)
            *error = QStringLiteral("The recordings folder could not be opened.");
        return false;
    }
    struct stat oldStat {};
    const QByteArray oldBytes = QFile::encodeName(oldName);
    if (::fstatat(rootFd, oldBytes.constData(), &oldStat, AT_SYMLINK_NOFOLLOW) != 0
        || !S_ISREG(oldStat.st_mode)) {
        ::close(rootFd);
        if (error)
            *error = QStringLiteral("The recording is no longer a regular file.");
        return false;
    }
    const QByteArray newBytes = QFile::encodeName(targetName);
    struct stat existing {};
    if (::fstatat(rootFd, newBytes.constData(), &existing, AT_SYMLINK_NOFOLLOW) == 0) {
        ::close(rootFd);
        if (error)
            *error = QStringLiteral("A file with that name already exists.");
        return false;
    }
    if (errno != ENOENT) {
        ::close(rootFd);
        if (error)
            *error = QStringLiteral("The new name could not be checked safely.");
        return false;
    }
    if (renameNoReplace(rootFd, oldBytes, newBytes) != 0) {
        const int saved = errno;
        ::close(rootFd);
        if (error)
            *error = saved == EEXIST ? QStringLiteral("A file with that name already exists.")
                                     : QStringLiteral("The file could not be renamed.");
        return false;
    }
    const QString oldJournal = QFileInfo(journalPathFor(oldCanonical)).fileName();
    const QString newJournal = QFileInfo(journalPathFor(root + QLatin1Char('/') + targetName)).fileName();
    if (!oldJournal.isEmpty() && !newJournal.isEmpty()) {
        struct stat jst {};
        const QByteArray oldJ = QFile::encodeName(oldJournal);
        const QByteArray newJ = QFile::encodeName(newJournal);
        if (::fstatat(rootFd, oldJ.constData(), &jst, AT_SYMLINK_NOFOLLOW) == 0
            && S_ISREG(jst.st_mode))
            renameNoReplace(rootFd, oldJ, newJ);
    }
    ::close(rootFd);
    refreshRecordings();
    emit stateChanged();
    return true;
}

bool AppController::deleteRecordingFile(const QString &path, QString *error)
{
    const QString root = QFileInfo(m_settings.recordingsDir).canonicalFilePath();
    QString name;
    if (!isContainedRecordingFile(root, path, &name, error)) {
        if (error && error->isEmpty())
            *error = QStringLiteral("The recording is not inside the recordings folder.");
        return false;
    }
    const QString canonical = root + QLatin1Char('/') + name;
    if (activeRecorderMatches(this, m_recorder, canonical)) {
        if (error)
            *error = QStringLiteral("Stop the recording before deleting it.");
        return false;
    }
    const int rootFd = ::open(QFile::encodeName(root).constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (rootFd < 0) {
        if (error)
            *error = QStringLiteral("The recordings folder could not be opened.");
        return false;
    }
    auto closeRoot = [&]() { ::close(rootFd); };
    const QByteArray nameBytes = QFile::encodeName(name);
    struct stat before {};
    if (::fstatat(rootFd, nameBytes.constData(), &before, AT_SYMLINK_NOFOLLOW) != 0) {
        closeRoot();
        if (error)
            *error = QStringLiteral("The recording is no longer present.");
        return false;
    }
    if (S_ISLNK(before.st_mode)) {
        closeRoot();
        if (error)
            *error = QStringLiteral("Symlinks cannot be deleted through the recording library.");
        return false;
    }
    if (!S_ISREG(before.st_mode)) {
        closeRoot();
        if (error)
            *error = QStringLiteral("The target is not a regular recording file.");
        return false;
    }
    const RecordingIdentity identity = inspectRecordingIdentity(canonical, m_settings);
    if (!identity.deletionEligible) {
        closeRoot();
        if (error)
            *error = identity.reason.isEmpty() ? QStringLiteral("The file is not eligible for deletion.")
                                               : identity.reason;
        return false;
    }
    const int fd = ::openat(rootFd, nameBytes.constData(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0) {
        const int saved = errno;
        closeRoot();
        if (error)
            *error = saved == ELOOP ? QStringLiteral("Symlinks cannot be deleted through the recording library.")
                                    : QStringLiteral("The recording could not be opened for a final identity check.");
        return false;
    }
    struct stat opened {};
    if (::fstat(fd, &opened) != 0 || !S_ISREG(opened.st_mode)
        || !sameStatIdentity(before, opened)) {
        ::close(fd);
        closeRoot();
        if (error)
            *error = QStringLiteral("The recording changed while it was being validated. Nothing was deleted.");
        return false;
    }
    ::close(fd);
    if (activeRecorderMatches(this, m_recorder, canonical)) {
        closeRoot();
        if (error)
            *error = QStringLiteral("Stop the recording before deleting it.");
        return false;
    }
    struct stat rightBefore {};
    if (::fstatat(rootFd, nameBytes.constData(), &rightBefore, AT_SYMLINK_NOFOLLOW) != 0
        || S_ISLNK(rightBefore.st_mode) || !S_ISREG(rightBefore.st_mode)
        || !sameStatIdentity(opened, rightBefore)) {
        closeRoot();
        if (error)
            *error = QStringLiteral("The recording changed while it was being validated. Nothing was deleted.");
        return false;
    }
    if (::unlinkat(rootFd, nameBytes.constData(), 0) != 0) {
        closeRoot();
        if (error)
            *error = QStringLiteral("The file could not be deleted.");
        return false;
    }
    const QString journalName = QFileInfo(journalPathFor(canonical)).fileName();
    if (!journalName.isEmpty() && !journalName.contains(QLatin1Char('/'))) {
        const QByteArray journalBytes = QFile::encodeName(journalName);
        struct stat jst {};
        if (::fstatat(rootFd, journalBytes.constData(), &jst, AT_SYMLINK_NOFOLLOW) == 0
            && S_ISREG(jst.st_mode))
            ::unlinkat(rootFd, journalBytes.constData(), 0);
    }
    closeRoot();
    refreshRecordings();
    emit stateChanged();
    return true;
}

void AppController::startRecording()
{
    if (m_recorder)
        return;
    m_vrResumeRecording = false;
    m_pendingRecord = true;
    emit stateChanged();
    if (!ensureCapture()) {
        m_pendingRecord = false;
    } else if (m_capture.running()) {
        m_pendingRecord = false;
        startRecorderInternal();
    }
}

void AppController::stopRecording()
{
    m_vrResumeRecording = false;
    if (!m_recorder)
        return;
    m_stoppingRecording = true;
    m_recorder->stop();
    m_stoppingRecording = false;
}

void AppController::toggleRecording()
{
    if (m_recorder)
        stopRecording();
    else
        startRecording();
}

void AppController::recordRecordingError(const QString &message, const QString &kind)
{
    RecordingErrorEntry e;
    e.timeMs = QDateTime::currentMSecsSinceEpoch();
    e.message = message;
    e.kind = kind;
    m_recordingErrors.append(e);
    while (m_recordingErrors.size() > 25)
        m_recordingErrors.removeFirst();
    emit statsChanged();
}

QVariantList AppController::recordingErrors() const
{
    QVariantList out;
    for (const RecordingErrorEntry &e : m_recordingErrors) {
        QVariantMap m;
        m[QStringLiteral("time_ms")] = double(e.timeMs);
        m[QStringLiteral("time")] = QDateTime::fromMSecsSinceEpoch(e.timeMs).toString(Qt::ISODate);
        m[QStringLiteral("message")] = e.message;
        m[QStringLiteral("kind")] = e.kind;
        out.append(m);
    }
    return out;
}

qint64 AppController::recordingSizeBytes() const
{
    return m_recorder ? m_recorder->stats().bytes : 0;
}

QString AppController::recordingResolution() const
{
    const MediaSession::Stats s = recordingStats();
    if (s.size.isValid())
        return QStringLiteral("%1x%2").arg(s.size.width()).arg(s.size.height());
    return QStringLiteral("%1x%2").arg(activeRecordingVideo().width).arg(activeRecordingVideo().height);
}

QString AppController::streamResolution() const
{
    const MediaSession::Stats s = streamStats();
    if (s.size.isValid())
        return QStringLiteral("%1x%2").arg(s.size.width()).arg(s.size.height());
    return QStringLiteral("%1x%2").arg(m_settings.streamingVideo.width).arg(m_settings.streamingVideo.height);
}

double AppController::recordingRemainingSeconds() const
{
    const qint64 free = diskFreeBytes();
    if (free <= 0)
        return -1.0;
    double kbps = 0.0;
    if (m_recorder) {
        const MediaSession::Stats s = m_recorder->stats();
        kbps = s.totalKbps > 0 ? double(s.totalKbps) : double(s.videoKbps);
    }
    if (kbps <= 0.0) {
        const SizeEstimate e = BitratePlanner::estimate(m_settings.recordingVideo,
                                                        m_settings.recordingAudio.audioBitrateKbps,
                                                        m_settings.recordingAudio.trackCount);
        kbps = double(e.bytesPerHour) * 8.0 / 3600.0 / 1000.0;
    }
    if (kbps <= 0.0)
        return -1.0;
    return double(free) / (kbps * 1000.0 / 8.0);
}

QVariantList AppController::combinedProfiles() const
{
    QVariantList out;
    for (const CombinedProfile &p : builtInCombinedProfiles()) {
        QVariantMap m;
        m[QStringLiteral("id")] = p.id;
        m[QStringLiteral("name")] = p.name;
        m[QStringLiteral("note")] = p.note;
        m[QStringLiteral("builtin")] = p.builtin;
        m[QStringLiteral("recording_profile")] = p.recordingProfileId;
        m[QStringLiteral("streaming_profile")] = p.streamingProfileId;
        m[QStringLiteral("configure_audio")] = p.configureAudio;
        out.append(m);
    }
    return out;
}

void AppController::startRecorderInternal()
{
    if (m_recorder)
        return;
    if (!m_capture.running()) {
        const QString msg = QStringLiteral("The capture source is not running.");
        m_recordingError = msg;
        m_recordingErrorKind = QStringLiteral("capture");
        recordRecordingError(msg, m_recordingErrorKind);
        showMessage(msg, QStringLiteral("error"));
        return;
    }
    AppSettings snapshot = m_settings;
    snapshot.recordingVideo = activeRecordingVideo();
    if (vrModeActive()) {
        snapshot.recordingSource = m_settings.vr.mirror;
        snapshot.container = QStringLiteral("mkv");
    }
    m_recordingError.clear();
    m_recordingErrorKind.clear();
    const HardwareCaps &caps = m_capsReady ? m_caps : HardwareCaps::cached();
    QString validationError;
    QStringList validationWarnings;
    if (!validateRecordingVideo(snapshot.recordingVideo, caps, &validationError, &validationWarnings)) {
        m_recordingError = validationError;
        m_recordingErrorKind = classifyRecordingError(validationError);
        if (m_recordingErrorKind == QStringLiteral("unknown"))
            m_recordingErrorKind = QStringLiteral("configuration");
        recordRecordingError(m_recordingError, m_recordingErrorKind);
        showMessage(validationError, QStringLiteral("error"));
        emit stateChanged();
        emit statsChanged();
        return;
    }
    for (const QString &w : validationWarnings)
        logWarn(QStringLiteral("recording"), w);
    if (m_captureRequestedFps > 0
        && (snapshot.recordingVideo.width > m_captureRequestedWidth
            || snapshot.recordingVideo.height > m_captureRequestedHeight
            || snapshot.recordingVideo.fps > m_captureRequestedFps)) {
        const QString msg = QStringLiteral("Recording is set to %1x%2 at %3 FPS, but the shared capture is running at "
                                           "%4x%5 at %6 FPS. Stop streaming and restart the capture so recording "
                                           "keeps its full settings.")
                                .arg(snapshot.recordingVideo.width).arg(snapshot.recordingVideo.height)
                                .arg(snapshot.recordingVideo.fps).arg(m_captureRequestedWidth)
                                .arg(m_captureRequestedHeight).arg(m_captureRequestedFps);
        m_recordingError = msg;
        m_recordingErrorKind = QStringLiteral("configuration");
        recordRecordingError(msg, m_recordingErrorKind);
        showMessage(msg, QStringLiteral("error"));
        emit stateChanged();
        emit statsChanged();
        return;
    }
    const qint64 free = diskFreeBytes();
    if (free >= 0 && free < 64LL * 1024 * 1024) {
        const QString msg = QStringLiteral("No space left for recording: %1 free. At least 64 MB is required.")
                                .arg(humanBytes(free));
        m_recordingError = msg;
        m_recordingErrorKind = QStringLiteral("disk");
        recordRecordingError(msg, m_recordingErrorKind);
        showMessage(msg, QStringLiteral("error"));
        emit stateChanged();
        emit statsChanged();
        return;
    }
    if (storageLow())
        logWarn(QStringLiteral("recording"), storageWarning());
    auto *session = new MediaSession(MediaSession::Mode::Record, &m_capture, &m_audio, this);
    connect(session, &MediaSession::finished, this, [this, session](bool ok, const QString &message) {
        if (m_recorder == session)
            m_recorder = nullptr;
        const QString clean = redactStreamText(message);
        if (!ok) {
            m_recordingError = clean;
            m_recordingErrorKind = classifyRecordingError(clean);
            recordRecordingError(m_recordingError, m_recordingErrorKind);
            showMessage(clean, QStringLiteral("error"));
        } else {
            showMessage(clean, QStringLiteral("success"));
        }
        session->deleteLater();
        m_recordingDiskWriteKbps = 0;
        m_lastRecordingBytes = 0;
        refreshOutputAssessment();
        emit stateChanged();
        refreshRecovery();
        refreshRecordings();
    });
    connect(session, &MediaSession::statsChanged, this, [this]() { emit stateChanged(); });

    QString error;
    if (!session->start(snapshot, &error)) {
        const QString clean = redactStreamText(error.isEmpty()
                                                   ? QStringLiteral("The recording could not start.")
                                                   : error);
        delete session;
        m_recordingError = clean;
        m_recordingErrorKind = classifyRecordingError(clean);
        recordRecordingError(m_recordingError, m_recordingErrorKind);
        showMessage(clean, QStringLiteral("error"));
        emit stateChanged();
        emit statsChanged();
        return;
    }
    m_recorder = session;
    m_lastRecordingPath = session->outputPath();
    m_lastRecordingBytes = 0;
    m_lastRecordingSampleMs = streamMonoMs();
    m_recordingDiskWriteKbps = 0;
    refreshOutputAssessment();
    showMessage(QStringLiteral("Recording started"), QStringLiteral("success"));
    emit stateChanged();
    emit statsChanged();
}

QString AppController::redactStreamText(const QString &text) const
{
    QString out = text;
    if (!m_settings.stream.streamKey.isEmpty())
        out.replace(m_settings.stream.streamKey, QStringLiteral("<redacted>"));
    for (const StreamDestination &d : m_settings.stream.destinations)
        if (!d.streamKey.isEmpty())
            out.replace(d.streamKey, QStringLiteral("<redacted>"));
    static const QRegularExpression url(QStringLiteral(R"(rtmps?://[^\s\"']+)"),
                                        QRegularExpression::CaseInsensitiveOption);
    out.replace(url, QStringLiteral("<stream-url>"));
    return out;
}

void AppController::recordStreamError(const QString &message, const QString &kind)
{
    StreamErrorEntry e;
    e.timeMs = QDateTime::currentMSecsSinceEpoch();
    e.message = redactStreamText(message);
    e.kind = kind;
    m_streamErrors.append(e);
    while (m_streamErrors.size() > 25)
        m_streamErrors.removeFirst();
    emit statsChanged();
}

QVariantList AppController::streamErrors() const
{
    QVariantList out;
    for (const StreamErrorEntry &e : m_streamErrors) {
        QVariantMap m;
        m[QStringLiteral("time_ms")] = double(e.timeMs);
        m[QStringLiteral("time")] = QDateTime::fromMSecsSinceEpoch(e.timeMs).toString(Qt::ISODate);
        m[QStringLiteral("message")] = e.message;
        m[QStringLiteral("kind")] = e.kind;
        out.append(m);
    }
    return out;
}

QVariantMap AppController::destinationJson(const StreamDestination &d) const
{
    QVariantMap m;
    m[QStringLiteral("id")] = d.id;
    m[QStringLiteral("name")] = d.name;
    m[QStringLiteral("provider_index")] = int(d.provider);
    m[QStringLiteral("provider")] = streamProviderName(d.provider);
    QString url = d.serverUrl.trimmed();
    if (url.isEmpty() && d.provider != StreamProvider::Custom)
        url = streamProviderUrl(d.provider);
    m[QStringLiteral("server_url_origin")] = StreamSupport::redactServerUrl(url);
    m[QStringLiteral("rtmps")] = url.startsWith(QStringLiteral("rtmps://"), Qt::CaseInsensitive);
    m[QStringLiteral("key_configured")] = !d.streamKey.trimmed().isEmpty();
    m[QStringLiteral("supports_hevc")] = d.supportsHevc;
    m[QStringLiteral("active")] = d.id == m_settings.stream.activeDestinationId;
    m[QStringLiteral("max_kbps")] = providerMaxKbps(d.provider);
    QString presetName;
    for (const StreamServer &s : streamServers(d.provider)) {
        if (s.url.compare(d.serverUrl.trimmed(), Qt::CaseInsensitive) == 0) {
            presetName = s.name;
            break;
        }
    }
    m[QStringLiteral("server_preset")] = presetName;
    return m;
}

QVariantMap AppController::presetJson(const VideoPreset &p, bool builtin) const
{
    QVariantMap m;
    m[QStringLiteral("id")] = p.id;
    m[QStringLiteral("name")] = p.name;
    m[QStringLiteral("builtin")] = builtin;
    m[QStringLiteral("note")] = p.note;
    m[QStringLiteral("width")] = p.video.width;
    m[QStringLiteral("height")] = p.video.height;
    m[QStringLiteral("fps")] = p.video.fps;
    m[QStringLiteral("codec")] = p.video.codec == Codec::HEVC ? QStringLiteral("hevc") : QStringLiteral("h264");
    m[QStringLiteral("bitrate_kbps")] = p.video.bitrateKbps;
    m[QStringLiteral("mode")] = p.video.mode == BitrateMode::Auto ? QStringLiteral("auto")
                                 : p.video.mode == BitrateMode::Vbr || p.video.mode == BitrateMode::Manual
                                       ? QStringLiteral("vbr") : QStringLiteral("cbr");
    m[QStringLiteral("keyframe_seconds")] = p.video.keyframeSeconds;
    return m;
}

QVariantList AppController::streamDestinations() const
{
    QVariantList out;
    for (const StreamDestination &d : m_settings.stream.destinations)
        out.append(destinationJson(d));
    return out;
}

QString AppController::streamDestinationName() const
{
    const StreamDestination *d = activeStreamDestination(m_settings.stream);
    return d ? d->name : streamProviderName(m_settings.stream.provider);
}

QVariantList AppController::streamServerList(int provider) const
{
    QVariantList out;
    for (const StreamServer &s : streamServers(StreamProvider(std::clamp(provider, 0, 2)))) {
        QVariantMap m;
        m[QStringLiteral("name")] = s.name;
        m[QStringLiteral("url")] = s.url;
        m[QStringLiteral("backup")] = s.backup;
        m[QStringLiteral("rtmps")] = s.url.startsWith(QStringLiteral("rtmps://"), Qt::CaseInsensitive);
        out.append(m);
    }
    return out;
}

QVariantList AppController::streamPresets() const
{
    QVariantList out;
    for (const VideoPreset &p : builtInStreamPresets())
        out.append(presetJson(p, true));
    for (const VideoPreset &p : m_settings.customStreamPresets)
        out.append(presetJson(p, false));
    return out;
}

bool AppController::validateStreamVideoForActive(const VideoSettings &v, QString *error,
                                                 QStringList *warnings) const
{
    return StreamSupport::validateStreamVideo(v, activeStreamDestination(m_settings.stream), m_caps,
                                              m_settings.stream, true, error, warnings);
}

QVariantMap AppController::createStreamDestination(const QString &nameIn, int provider,
                                                   const QString &serverUrl,
                                                   const QString &streamKey, bool supportsHevc)
{
    auto fail = [](const QString &message) {
        return QVariantMap{{QStringLiteral("ok"), false}, {QStringLiteral("error"), message}};
    };
    const QString name = nameIn.trimmed();
    if (name.isEmpty())
        return fail(QStringLiteral("A destination name is required."));
    if (provider < 0 || provider > 2)
        return fail(QStringLiteral("Provider must be YouTube, Twitch or Custom."));
    const StreamProvider p = StreamProvider(provider);
    if (supportsHevc && p != StreamProvider::Custom)
        return fail(QStringLiteral("HEVC over Enhanced RTMP is only available for custom destinations. YouTube and Twitch RTMP ingest expect H.264."));
    QString url = serverUrl.trimmed();
    if (url.isEmpty()) {
        if (p == StreamProvider::Custom)
            return fail(QStringLiteral("A custom destination needs a server URL starting with rtmp:// or rtmps://."));
        url = streamServers(p).first().url;
    } else if (!StreamSupport::isRtmpUrl(url)) {
        return fail(QStringLiteral("The server URL must start with rtmp:// or rtmps:// and include a host."));
    }
    const QString key = streamKey.trimmed();
    if (key.contains(QRegularExpression(QStringLiteral("\\s"))))
        return fail(QStringLiteral("The stream key must not contain whitespace."));
    StreamDestination d;
    d.name = name;
    d.provider = p;
    d.serverUrl = url;
    d.streamKey = key;
    d.supportsHevc = supportsHevc;
    QString base = destinationSlug(name);
    QString id = base;
    for (int n = 2; findStreamDestination(m_settings.stream, id); ++n)
        id = base + QLatin1Char('-') + QString::number(n);
    d.id = id;
    m_settings.stream.destinations.append(d);
    m_stream->refreshDerived();
    markDirty();
    setLogSecrets(streamLogSecrets(m_settings));
    emit destinationsChanged();
    emit stateChanged();
    return QVariantMap{{QStringLiteral("ok"), true},
                       {QStringLiteral("id"), id},
                       {QStringLiteral("destination"), destinationJson(d)}};
}

QVariantMap AppController::updateStreamDestination(const QString &id, const QString &nameIn,
                                                   int provider, const QString &serverUrl,
                                                   const QString &streamKey, bool clearKey,
                                                   bool supportsHevc)
{
    auto fail = [](const QString &message) {
        return QVariantMap{{QStringLiteral("ok"), false}, {QStringLiteral("error"), message}};
    };
    StreamDestination *d = findStreamDestination(m_settings.stream, id);
    if (!d)
        return fail(QStringLiteral("Destination not found: %1").arg(id));
    const QString name = nameIn.trimmed();
    if (name.isEmpty())
        return fail(QStringLiteral("A destination name is required."));
    if (provider < 0 || provider > 2)
        return fail(QStringLiteral("Provider must be YouTube, Twitch or Custom."));
    const StreamProvider p = StreamProvider(provider);
    if (supportsHevc && p != StreamProvider::Custom)
        return fail(QStringLiteral("HEVC over Enhanced RTMP is only available for custom destinations. Select H.264 for YouTube and Twitch."));
    QString url = serverUrl.trimmed();
    if (p != d->provider && url.isEmpty()) {
        if (p != StreamProvider::Custom)
            url = streamServers(p).first().url;
        else if (!StreamSupport::isRtmpUrl(d->serverUrl))
            return fail(QStringLiteral("A custom destination needs a server URL starting with rtmp:// or rtmps://."));
    }
    if (!url.isEmpty() && !StreamSupport::isRtmpUrl(url))
        return fail(QStringLiteral("The server URL must start with rtmp:// or rtmps:// and include a host."));
    const QString key = streamKey.trimmed();
    if (!clearKey && !key.isEmpty() && key.contains(QRegularExpression(QStringLiteral("\\s"))))
        return fail(QStringLiteral("The stream key must not contain whitespace."));
    d->name = name;
    d->provider = p;
    if (!url.isEmpty())
        d->serverUrl = url;
    d->supportsHevc = supportsHevc;
    if (clearKey)
        d->streamKey.clear();
    else if (!key.isEmpty())
        d->streamKey = key;
    if (d->id == m_settings.stream.activeDestinationId)
        syncStreamFromActive(m_settings.stream);
    m_stream->refreshDerived();
    markDirty();
    setLogSecrets(streamLogSecrets(m_settings));
    emit destinationsChanged();
    emit stateChanged();
    return QVariantMap{{QStringLiteral("ok"), true}, {QStringLiteral("destination"), destinationJson(*d)}};
}

bool AppController::deleteStreamDestination(const QString &id)
{
    int index = -1;
    for (int i = 0; i < m_settings.stream.destinations.size(); ++i) {
        if (m_settings.stream.destinations.at(i).id == id) {
            index = i;
            break;
        }
    }
    if (index < 0)
        return false;
    if (m_settings.stream.destinations.size() <= 1)
        return false;
    if (id == m_settings.stream.activeDestinationId && (m_streamer || m_streamReconnecting || m_pendingStream)) {
        showMessage(QStringLiteral("Stop streaming before deleting the active destination."),
                    QStringLiteral("error"));
        return false;
    }
    const bool wasActive = id == m_settings.stream.activeDestinationId;
    m_settings.stream.destinations.removeAt(index);
    SecretStore::clear(SecretStore::accountFor(m_store.path(), id));
    if (wasActive) {
        m_settings.stream.activeDestinationId = m_settings.stream.destinations.first().id;
        syncStreamFromActive(m_settings.stream);
    }
    m_stream->refreshDerived();
    markDirty();
    setLogSecrets(streamLogSecrets(m_settings));
    emit destinationsChanged();
    emit stateChanged();
    return true;
}

bool AppController::setActiveStreamDestination(const QString &id)
{
    StreamDestination *d = findStreamDestination(m_settings.stream, id);
    if (!d)
        return false;
    m_settings.stream.activeDestinationId = d->id;
    syncStreamFromActive(m_settings.stream);
    m_stream->refreshDerived();
    markDirty();
    setLogSecrets(streamLogSecrets(m_settings));
    if (m_streamer || m_streamReconnecting)
        showMessage(QStringLiteral("The active destination will change for the next stream."),
                    QStringLiteral("info"));
    emit destinationsChanged();
    emit stateChanged();
    return true;
}

QVariantMap AppController::testStreamConnection(const QString &destinationId) const
{
    auto fail = [](const QString &message, const QString &host = {}, int port = 0, bool tls = false) {
        return QVariantMap{{QStringLiteral("reachable"), false},
                           {QStringLiteral("tls"), tls},
                           {QStringLiteral("tls_handshake"), false},
                           {QStringLiteral("key_sent"), false},
                           {QStringLiteral("host"), host},
                           {QStringLiteral("port"), port},
                           {QStringLiteral("error"), message}};
    };
    const StreamDestination *d = destinationId.trimmed().isEmpty()
                                     ? activeStreamDestination(m_settings.stream)
                                     : findStreamDestination(m_settings.stream, destinationId);
    if (!destinationId.trimmed().isEmpty() && !d)
        return fail(QStringLiteral("Destination not found: %1").arg(destinationId));
    QString url;
    if (d) {
        url = d->serverUrl.trimmed();
        if (url.isEmpty() && d->provider != StreamProvider::Custom)
            url = streamProviderUrl(d->provider);
    } else {
        url = StreamSupport::serverUrlFor(m_settings.stream);
    }
    if (!StreamSupport::isRtmpUrl(url, nullptr))
        return fail(QStringLiteral("No valid RTMP or RTMPS URL is configured for this destination."));
    const QUrl parsed(url);
    const bool tls = url.startsWith(QStringLiteral("rtmps://"), Qt::CaseInsensitive);
    const int port = parsed.port(tls ? 443 : 1935);
    bool connected = false;
    bool handshake = false;
    QString connectionError;
    if (tls) {
        QSslSocket socket;
        socket.connectToHostEncrypted(parsed.host(), quint16(port));
        connected = socket.waitForConnected(3000);
        if (connected) {
            handshake = socket.waitForEncrypted(3000);
            if (!handshake)
                connectionError = socket.errorString();
        } else {
            connectionError = socket.errorString();
        }
        socket.abort();
    } else {
        QTcpSocket socket;
        socket.connectToHost(parsed.host(), quint16(port));
        connected = socket.waitForConnected(3000);
        if (!connected)
            connectionError = socket.errorString();
        socket.abort();
    }
    QVariantMap out;
    out[QStringLiteral("host")] = parsed.host();
    out[QStringLiteral("port")] = port;
    out[QStringLiteral("tls")] = tls;
    out[QStringLiteral("tls_handshake")] = handshake;
    out[QStringLiteral("key_sent")] = false;
    if (d) {
        out[QStringLiteral("destination_id")] = d->id;
        out[QStringLiteral("destination_name")] = d->name;
        out[QStringLiteral("provider")] = streamProviderName(d->provider);
    }
    const bool reachable = tls ? handshake : connected;
    out[QStringLiteral("reachable")] = reachable;
    if (reachable) {
        out[QStringLiteral("note")] = tls
            ? QStringLiteral("TLS connection and certificate check succeeded. The stream key was not sent.")
            : QStringLiteral("TCP connection succeeded. The stream key was not sent.");
    } else {
        out[QStringLiteral("error")] = connectionError.isEmpty()
            ? QStringLiteral("Could not connect to the streaming server.") : connectionError;
    }
    return out;
}

QVariantMap AppController::applyStreamVideo(const QVariantMap &patch)
{
    auto fail = [](const QString &message) {
        return QVariantMap{{QStringLiteral("ok"), false}, {QStringLiteral("error"), message}};
    };
    if (!m_capsReady)
        return fail(QStringLiteral("Hardware capabilities are still being detected. Try again in a moment."));
    static const QStringList allowed{
        QStringLiteral("width"), QStringLiteral("height"), QStringLiteral("fps"),
        QStringLiteral("codec"), QStringLiteral("codec_index"), QStringLiteral("codecIndex"),
        QStringLiteral("encoder"), QStringLiteral("encoder_index"), QStringLiteral("encoderIndex"),
        QStringLiteral("ten_bit"), QStringLiteral("tenBit"), QStringLiteral("color_range"),
        QStringLiteral("full_range"), QStringLiteral("bitrate_mode"), QStringLiteral("mode_index"),
        QStringLiteral("modeIndex"), QStringLiteral("bitrate_kbps"), QStringLiteral("bitrateKbps"),
        QStringLiteral("min_bitrate_kbps"), QStringLiteral("minBitrateKbps"),
        QStringLiteral("max_bitrate_kbps"), QStringLiteral("maxBitrateKbps"),
        QStringLiteral("keyframe_seconds"), QStringLiteral("keyframeSeconds"),
        QStringLiteral("encoder_preset"), QStringLiteral("encoderPreset"),
        QStringLiteral("custom_options"), QStringLiteral("customOptions"),
        QStringLiteral("scaling"), QStringLiteral("scaling_index"), QStringLiteral("scalingIndex"),
        QStringLiteral("color_format"), QStringLiteral("colorFormat")};
    for (auto it = patch.begin(); it != patch.end(); ++it) {
        if (!allowed.contains(it.key()))
            return fail(QStringLiteral("Unknown streaming video setting: %1").arg(it.key()));
    }
    auto readInt = [&patch](const QStringList &keys, int *out, QString *error) -> bool {
        for (const QString &k : keys) {
            if (!patch.contains(k))
                continue;
            bool ok = false;
            const int v = patch.value(k).toInt(&ok);
            if (!ok) {
                *error = QStringLiteral("%1 must be an integer.").arg(k);
                return false;
            }
            *out = v;
            return true;
        }
        return true;
    };
    VideoSettings v = m_settings.streamingVideo;
    QString error;
    if (!readInt({QStringLiteral("width")}, &v.width, &error)) return fail(error);
    if (!readInt({QStringLiteral("height")}, &v.height, &error)) return fail(error);
    if (!readInt({QStringLiteral("fps")}, &v.fps, &error)) return fail(error);
    if (!readInt({QStringLiteral("bitrate_kbps"), QStringLiteral("bitrateKbps")}, &v.bitrateKbps, &error)) return fail(error);
    if (!readInt({QStringLiteral("min_bitrate_kbps"), QStringLiteral("minBitrateKbps")}, &v.minBitrateKbps, &error)) return fail(error);
    if (!readInt({QStringLiteral("max_bitrate_kbps"), QStringLiteral("maxBitrateKbps")}, &v.maxBitrateKbps, &error)) return fail(error);
    if (!readInt({QStringLiteral("keyframe_seconds"), QStringLiteral("keyframeSeconds")}, &v.keyframeSeconds, &error)) return fail(error);
    if (patch.contains(QStringLiteral("codec"))) {
        const QString c = patch.value(QStringLiteral("codec")).toString().trimmed().toLower();
        if (c == QLatin1String("h264") || c == QLatin1String("h.264") || c == QLatin1String("avc"))
            v.codec = Codec::H264;
        else if (c == QLatin1String("hevc") || c == QLatin1String("h265") || c == QLatin1String("h.265"))
            v.codec = Codec::HEVC;
        else
            return fail(QStringLiteral("codec must be h264 or hevc."));
    }
    int codecIndex = int(v.codec);
    if (readInt({QStringLiteral("codec_index"), QStringLiteral("codecIndex")}, &codecIndex, &error)) {
        if (patch.contains(QStringLiteral("codec_index")) || patch.contains(QStringLiteral("codecIndex"))) {
            if (codecIndex < 0 || codecIndex > 1) return fail(QStringLiteral("codec index must be 0 (H.264) or 1 (HEVC)."));
            v.codec = Codec(codecIndex);
        }
    } else return fail(error);
    if (patch.contains(QStringLiteral("encoder"))) {
        const QString e = patch.value(QStringLiteral("encoder")).toString().trimmed().toLower();
        if (e == QLatin1String("auto")) v.encoder = EncoderPreference::Auto;
        else if (e == QLatin1String("hardware") || e == QLatin1String("hw")) v.encoder = EncoderPreference::Hardware;
        else if (e == QLatin1String("software") || e == QLatin1String("cpu")) v.encoder = EncoderPreference::Software;
        else return fail(QStringLiteral("encoder must be auto, hardware or software."));
    }
    int encoderIndex = int(v.encoder);
    if (readInt({QStringLiteral("encoder_index"), QStringLiteral("encoderIndex")}, &encoderIndex, &error)) {
        if (patch.contains(QStringLiteral("encoder_index")) || patch.contains(QStringLiteral("encoderIndex"))) {
            if (encoderIndex < 0 || encoderIndex > 2) return fail(QStringLiteral("encoder index must be 0 (auto), 1 (hardware) or 2 (software)."));
            v.encoder = EncoderPreference(encoderIndex);
        }
    } else return fail(error);
    if (patch.contains(QStringLiteral("codec")) && patch.contains(QStringLiteral("codec_index")))
        return fail(QStringLiteral("Use either codec or codec_index, not both."));
    if (patch.contains(QStringLiteral("ten_bit")) || patch.contains(QStringLiteral("tenBit"))) {
        const QVariant tv = patch.contains(QStringLiteral("ten_bit")) ? patch.value(QStringLiteral("ten_bit")) : patch.value(QStringLiteral("tenBit"));
        if (!tv.canConvert<bool>()) return fail(QStringLiteral("ten_bit must be a boolean."));
        v.tenBit = tv.toBool();
    }
    if (patch.contains(QStringLiteral("color_range"))) {
        const QString r = patch.value(QStringLiteral("color_range")).toString().trimmed().toLower();
        if (r == QLatin1String("full")) v.range = ColorRange::Full;
        else if (r == QLatin1String("limited") || r == QLatin1String("tv")) v.range = ColorRange::Limited;
        else return fail(QStringLiteral("color_range must be full or limited."));
    }
    if (patch.contains(QStringLiteral("full_range"))) {
        if (!patch.value(QStringLiteral("full_range")).canConvert<bool>()) return fail(QStringLiteral("full_range must be a boolean."));
        v.range = patch.value(QStringLiteral("full_range")).toBool() ? ColorRange::Full : ColorRange::Limited;
    }
    if (patch.contains(QStringLiteral("bitrate_mode"))) {
        const QString m = patch.value(QStringLiteral("bitrate_mode")).toString().trimmed().toLower();
        if (m == QLatin1String("auto") || m == QLatin1String("automatic")) v.mode = BitrateMode::Auto;
        else if (m == QLatin1String("cbr") || m == QLatin1String("constant")) v.mode = BitrateMode::Cbr;
        else if (m == QLatin1String("vbr") || m == QLatin1String("variable")) v.mode = BitrateMode::Vbr;
        else if (m == QLatin1String("quality")) return fail(QStringLiteral("Quality-based rate control is for recordings. Streaming supports auto, cbr or vbr."));
        else return fail(QStringLiteral("bitrate_mode must be auto, cbr or vbr."));
    }
    int modeIndex = -1;
    if (patch.contains(QStringLiteral("mode_index")) || patch.contains(QStringLiteral("modeIndex"))) {
        if (patch.contains(QStringLiteral("bitrate_mode"))) return fail(QStringLiteral("Use either bitrate_mode or mode_index, not both."));
        if (!readInt({QStringLiteral("mode_index"), QStringLiteral("modeIndex")}, &modeIndex, &error)) return fail(error);
        if (modeIndex == 1) v.mode = BitrateMode::Auto;
        else if (modeIndex == 3) v.mode = BitrateMode::Cbr;
        else if (modeIndex == 4 || modeIndex == 2) v.mode = BitrateMode::Vbr;
        else return fail(QStringLiteral("Streaming bitrate mode must be automatic (1), constant (3) or variable (4)."));
    }
    auto readString = [&patch](const QStringList &keys, QString *out) -> bool {
        for (const QString &k : keys) {
            if (patch.contains(k)) {
                *out = patch.value(k).toString();
                return true;
            }
        }
        return false;
    };
    QString s;
    if (readString({QStringLiteral("encoder_preset"), QStringLiteral("encoderPreset")}, &s))
        v.encoderPreset = s.trimmed();
    if (readString({QStringLiteral("custom_options"), QStringLiteral("customOptions")}, &s))
        v.customOptions = s.trimmed();
    if (readString({QStringLiteral("color_format"), QStringLiteral("colorFormat")}, &s)) {
        s = s.trimmed().toLower();
        v.colorFormat = (s == QLatin1String("auto")) ? QString() : s;
    }
    if (patch.contains(QStringLiteral("scaling"))) {
        const QString scl = patch.value(QStringLiteral("scaling")).toString().trimmed().toLower();
        static const QStringList scales{QStringLiteral("nearest"), QStringLiteral("bilinear"), QStringLiteral("bicubic"), QStringLiteral("lanczos")};
        if (!scales.contains(scl)) return fail(QStringLiteral("scaling must be nearest, bilinear, bicubic or lanczos."));
        v.scaling = scl;
    }
    int scalingIndex = -1;
    if (readInt({QStringLiteral("scaling_index"), QStringLiteral("scalingIndex")}, &scalingIndex, &error) && scalingIndex >= 0) {
        static const QStringList scales{QStringLiteral("nearest"), QStringLiteral("bilinear"), QStringLiteral("bicubic"), QStringLiteral("lanczos")};
        if (scalingIndex >= scales.size()) return fail(QStringLiteral("scaling index must be 0-3."));
        v.scaling = scales.at(scalingIndex);
    } else if (!error.isEmpty()) return fail(error);
    QStringList warnings;
    if (!validateStreamVideoForActive(v, &error, &warnings))
        return QVariantMap{{QStringLiteral("ok"), false}, {QStringLiteral("error"), error},
                           {QStringLiteral("warnings"), QVariantList(warnings.begin(), warnings.end())}};
    m_settings.streamingVideo = v;
    m_streamingVideo->refreshDerived();
    markDirty();
    emit stateChanged();
    return QVariantMap{{QStringLiteral("ok"), true},
                       {QStringLiteral("warnings"), QVariantList(warnings.begin(), warnings.end())},
                       {QStringLiteral("applies_to"), (m_streamer || m_streamReconnecting)
                                                        ? QStringLiteral("next stream") : QStringLiteral("next start")}};
}

QVariantMap AppController::applyStreamOptions(const QVariantMap &patch)
{
    auto fail = [](const QString &message) {
        return QVariantMap{{QStringLiteral("ok"), false}, {QStringLiteral("error"), message}};
    };
    static const QStringList allowed{
        QStringLiteral("auto_reconnect"), QStringLiteral("reconnect_max_attempts"),
        QStringLiteral("reconnect_initial_delay_ms"), QStringLiteral("reconnect_max_delay_ms"),
        QStringLiteral("auto_bitrate_min_kbps"), QStringLiteral("auto_bitrate_max_kbps"),
        QStringLiteral("preview")};
    for (auto it = patch.begin(); it != patch.end(); ++it) {
        if (!allowed.contains(it.key()))
            return fail(QStringLiteral("Unknown streaming option: %1").arg(it.key()));
    }
    AppSettings candidate = m_settings;
    auto readInt = [&patch](const QString &key, int *out) -> QString {
        if (!patch.contains(key))
            return {};
        bool ok = false;
        const int v = patch.value(key).toInt(&ok);
        if (!ok)
            return QStringLiteral("%1 must be an integer.").arg(key);
        *out = v;
        return {};
    };
    auto readBool = [&patch](const QString &key, bool *out) -> QString {
        if (!patch.contains(key))
            return {};
        const QVariant v = patch.value(key);
        if (!v.canConvert<bool>())
            return QStringLiteral("%1 must be a boolean.").arg(key);
        *out = v.toBool();
        return {};
    };
    QString e;
    if (!(e = readBool(QStringLiteral("auto_reconnect"), &candidate.stream.autoReconnect)).isEmpty()) return fail(e);
    if (!(e = readBool(QStringLiteral("preview"), &candidate.stream.previewEnabled)).isEmpty()) return fail(e);
    if (!(e = readInt(QStringLiteral("reconnect_max_attempts"), &candidate.stream.reconnectMaxAttempts)).isEmpty()) return fail(e);
    if (!(e = readInt(QStringLiteral("reconnect_initial_delay_ms"), &candidate.stream.reconnectInitialDelayMs)).isEmpty()) return fail(e);
    if (!(e = readInt(QStringLiteral("reconnect_max_delay_ms"), &candidate.stream.reconnectMaxDelayMs)).isEmpty()) return fail(e);
    if (!(e = readInt(QStringLiteral("auto_bitrate_min_kbps"), &candidate.stream.autoBitrateMinKbps)).isEmpty()) return fail(e);
    if (!(e = readInt(QStringLiteral("auto_bitrate_max_kbps"), &candidate.stream.autoBitrateMaxKbps)).isEmpty()) return fail(e);
    if (candidate.stream.reconnectMaxAttempts < 0 || candidate.stream.reconnectMaxAttempts > 50)
        return fail(QStringLiteral("reconnect_max_attempts must be between 0 and 50."));
    if (candidate.stream.reconnectInitialDelayMs < 250 || candidate.stream.reconnectInitialDelayMs > 60000)
        return fail(QStringLiteral("reconnect_initial_delay_ms must be between 250 and 60000."));
    if (candidate.stream.reconnectMaxDelayMs < candidate.stream.reconnectInitialDelayMs
        || candidate.stream.reconnectMaxDelayMs > 300000)
        return fail(QStringLiteral("reconnect_max_delay_ms must be at least the initial delay and at most 300000."));
    if (candidate.stream.autoBitrateMinKbps < 500 || candidate.stream.autoBitrateMinKbps > 200000)
        return fail(QStringLiteral("auto_bitrate_min_kbps must be between 500 and 200000."));
    if (candidate.stream.autoBitrateMaxKbps < 0 || candidate.stream.autoBitrateMaxKbps > 200000)
        return fail(QStringLiteral("auto_bitrate_max_kbps must be between 0 and 200000 (0 means destination maximum)."));
    if (candidate.stream.autoBitrateMaxKbps > 0 && candidate.stream.autoBitrateMaxKbps < candidate.stream.autoBitrateMinKbps)
        return fail(QStringLiteral("auto_bitrate_max_kbps must be at least auto_bitrate_min_kbps."));
    const StreamDestination *dest = activeStreamDestination(candidate.stream);
    const int destMax = providerMaxKbps(dest ? dest->provider : candidate.stream.provider);
    if (candidate.stream.autoBitrateMinKbps > destMax)
        return fail(QStringLiteral("Automatic bitrate minimum (%1 kbit/s) is above the destination limit of %2 kbit/s.")
                        .arg(candidate.stream.autoBitrateMinKbps).arg(destMax));
    if (candidate.stream.autoBitrateMaxKbps > destMax)
        return fail(QStringLiteral("Automatic bitrate maximum (%1 kbit/s) is above the destination limit of %2 kbit/s.")
                        .arg(candidate.stream.autoBitrateMaxKbps).arg(destMax));
    if (candidate.streamingVideo.mode == BitrateMode::Auto && !m_capsReady)
        return fail(QStringLiteral("Hardware capabilities are still being detected. Try again in a moment."));
    if (candidate.streamingVideo.mode == BitrateMode::Auto) {
        QString error;
        if (!StreamSupport::validateStreamVideo(candidate.streamingVideo, dest, m_caps,
                                                candidate.stream, true, &error, nullptr))
            return fail(error);
    }
    m_settings = candidate;
    m_stream->refreshDerived();
    markDirty();
    emit stateChanged();
    return QVariantMap{{QStringLiteral("ok"), true},
                       {QStringLiteral("applies_to"), (m_streamer || m_streamReconnecting)
                                                        ? QStringLiteral("next stream") : QStringLiteral("next start")}};
}

QVariantMap AppController::streamPresetStatus(const QString &id) const
{
    auto fail = [](const QString &message, const QString &name = {}) {
        return QVariantMap{{QStringLiteral("ok"), false}, {QStringLiteral("error"), message},
                           {QStringLiteral("name"), name}};
    };
    const VideoPreset *preset = findStreamPreset(m_settings.customStreamPresets, id);
    if (!preset)
        return fail(QStringLiteral("Streaming preset not found: %1").arg(id));
    if (!m_capsReady)
        return fail(QStringLiteral("Hardware capabilities are still being detected."), preset->name);
    QString error;
    QStringList warnings;
    const bool ok = validateStreamVideoForActive(preset->video, &error, &warnings);
    QVariantMap out{{QStringLiteral("ok"), ok},
                    {QStringLiteral("name"), preset->name},
                    {QStringLiteral("builtin"), preset->builtin},
                    {QStringLiteral("warnings"), QVariantList(warnings.begin(), warnings.end())}};
    if (!ok)
        out[QStringLiteral("error")] = error;
    return out;
}

QVariantMap AppController::applyStreamPreset(const QString &id)
{
    auto fail = [](const QString &message) {
        return QVariantMap{{QStringLiteral("ok"), false}, {QStringLiteral("error"), message}};
    };
    const VideoPreset *preset = findStreamPreset(m_settings.customStreamPresets, id);
    if (!preset)
        return fail(QStringLiteral("Streaming preset not found: %1").arg(id));
    if (!m_capsReady)
        return fail(QStringLiteral("Hardware capabilities are still being detected. Try again in a moment."));
    QString error;
    QStringList warnings;
    if (!validateStreamVideoForActive(preset->video, &error, &warnings))
        return QVariantMap{{QStringLiteral("ok"), false}, {QStringLiteral("error"), error},
                           {QStringLiteral("name"), preset->name},
                           {QStringLiteral("warnings"), QVariantList(warnings.begin(), warnings.end())}};
    m_settings.streamingVideo = preset->video;
    m_streamingVideo->refreshDerived();
    markDirty();
    emit stateChanged();
    return QVariantMap{{QStringLiteral("ok"), true},
                       {QStringLiteral("name"), preset->name},
                       {QStringLiteral("warnings"), QVariantList(warnings.begin(), warnings.end())}};
}

QVariantMap AppController::saveStreamPreset(const QString &nameIn)
{
    auto fail = [](const QString &message) {
        return QVariantMap{{QStringLiteral("ok"), false}, {QStringLiteral("error"), message}};
    };
    const QString name = nameIn.trimmed();
    if (name.isEmpty())
        return fail(QStringLiteral("A preset name is required."));
    for (const VideoPreset &p : builtInStreamPresets())
        if (p.name.compare(name, Qt::CaseInsensitive) == 0)
            return fail(QStringLiteral("That name belongs to a built-in streaming preset."));
    if (!m_capsReady)
        return fail(QStringLiteral("Hardware capabilities are still being detected. Try again in a moment."));
    QString error;
    QStringList warnings;
    if (!validateStreamVideoForActive(m_settings.streamingVideo, &error, &warnings))
        return fail(QStringLiteral("Cannot save an invalid streaming profile: %1").arg(error));
    VideoPreset p;
    p.name = name;
    p.video = m_settings.streamingVideo;
    p.builtin = false;
    p.note = QStringLiteral("Custom streaming preset: %1x%2 %3 FPS %4")
                 .arg(p.video.width).arg(p.video.height).arg(p.video.fps).arg(p.video.bitrateKbps);
    QString base = QStringLiteral("stream-custom-") + destinationSlug(name);
    QString id = base;
    bool replaced = false;
    for (int i = 0; i < m_settings.customStreamPresets.size(); ++i) {
        VideoPreset &existing = m_settings.customStreamPresets[i];
        if (existing.name.compare(name, Qt::CaseInsensitive) == 0) {
            p.id = existing.id;
            existing = p;
            replaced = true;
            id = p.id;
            break;
        }
    }
    if (!replaced) {
        for (int n = 2; findStreamPreset(m_settings.customStreamPresets, id); ++n)
            id = base + QLatin1Char('-') + QString::number(n);
        p.id = id;
        m_settings.customStreamPresets.append(p);
    }
    markDirty();
    emit presetsChanged();
    return QVariantMap{{QStringLiteral("ok"), true}, {QStringLiteral("id"), id},
                       {QStringLiteral("replaced"), replaced}};
}

bool AppController::deleteStreamPreset(const QString &id)
{
    for (int i = 0; i < m_settings.customStreamPresets.size(); ++i) {
        if (m_settings.customStreamPresets.at(i).id == id) {
            m_settings.customStreamPresets.removeAt(i);
            markDirty();
            emit presetsChanged();
            return true;
        }
    }
    return false;
}

void AppController::startStreaming()
{
    m_vrResumeStreaming = false;
    startStreamingAttempt(false);
}

void AppController::startStreamingAttempt(bool reconnect)
{
    if (m_streamer)
        return;
    if (!reconnect) {
        m_streamReconnectTimer.stop();
        m_streamReconnecting = false;
        m_streamReconnectAttempt = 0;
        m_streamUserStopping = false;
        m_streamError.clear();
        m_streamErrorKind.clear();
        m_streamAdaptiveActive = false;
        m_streamAutoTargetKbps = 0;
        m_streamState = QStringLiteral("Connecting");
    } else {
        m_streamState = QStringLiteral("Reconnecting");
    }
    const HardwareCaps &caps = m_capsReady ? m_caps : HardwareCaps::cached();
    QString error;
    QStringList warnings;
    if (!StreamSupport::validateStream(m_settings, caps, true, &error, &warnings)) {
        handleStreamStartFailure(error);
        return;
    }
    if (m_recorder && m_capture.running() && m_captureRequestedFps > 0
        && (m_settings.streamingVideo.width > m_captureRequestedWidth
            || m_settings.streamingVideo.height > m_captureRequestedHeight
            || m_settings.streamingVideo.fps > m_captureRequestedFps)) {
        handleStreamStartFailure(
            QStringLiteral("Streaming is set to %1x%2 at %3 FPS, but the shared capture is running at "
                           "%4x%5 at %6 FPS. Stop recording and restart streaming so the capture "
                           "covers the streaming settings.")
                .arg(m_settings.streamingVideo.width).arg(m_settings.streamingVideo.height)
                .arg(m_settings.streamingVideo.fps).arg(m_captureRequestedWidth)
                .arg(m_captureRequestedHeight).arg(m_captureRequestedFps));
        return;
    }
    for (const QString &w : warnings)
        logInfo(QStringLiteral("stream"), w);
    m_pendingStream = true;
    emit stateChanged();
    if (!ensureCapture()) {
        m_pendingStream = false;
        handleStreamStartFailure(m_message.isEmpty()
                                     ? QStringLiteral("The capture source could not start.") : m_message);
        return;
    }
    if (m_capture.running() && m_pendingStream) {
        m_pendingStream = false;
        startStreamerInternal();
    }
}

void AppController::handleStreamStartFailure(const QString &error)
{
    const QString clean = redactStreamText(error);
    const QString kind = StreamSupport::classifyError(clean);
    m_streamError = clean;
    m_streamErrorKind = kind;
    recordStreamError(clean, kind);
    if (m_streamUserStopping) {
        m_streamState = QStringLiteral("Offline");
        emit stateChanged();
        emit statsChanged();
        return;
    }
    if (StreamSupport::retryableError(kind) && m_settings.stream.autoReconnect) {
        scheduleStreamReconnect(clean);
        return;
    }
    m_streamReconnecting = false;
    m_streamReconnectTimer.stop();
    m_streamState = QStringLiteral("Error");
    showMessage(clean, QStringLiteral("error"));
    logError(QStringLiteral("stream"), QStringLiteral("start failed: %1").arg(clean));
    emit stateChanged();
    emit statsChanged();
}

void AppController::scheduleStreamReconnect(const QString &error)
{
    const QString kind = StreamSupport::classifyError(error);
    m_streamError = redactStreamText(error);
    m_streamErrorKind = kind;
    if (m_streamUserStopping) {
        m_streamState = QStringLiteral("Offline");
        emit stateChanged();
        emit statsChanged();
        return;
    }
    if (!StreamSupport::retryableError(kind) || !m_settings.stream.autoReconnect) {
        m_streamReconnecting = false;
        m_streamReconnectTimer.stop();
        m_streamState = QStringLiteral("Error");
        const QString why = !StreamSupport::retryableError(kind)
                                ? QStringLiteral("This error cannot be retried automatically.")
                                : QStringLiteral("Automatic reconnection is disabled.");
        showMessage(QStringLiteral("Stream stopped: %1 (%2)").arg(m_streamError, why),
                    QStringLiteral("error"));
        emit stateChanged();
        emit statsChanged();
        return;
    }
    const int maxAttempts = std::max(0, m_settings.stream.reconnectMaxAttempts);
    if (m_streamReconnectAttempt >= maxAttempts) {
        m_streamReconnecting = false;
        m_streamReconnectTimer.stop();
        m_streamState = QStringLiteral("Error");
        showMessage(QStringLiteral("Stream disconnected: %1. Reconnection limit (%2 attempts) reached.")
                        .arg(m_streamError).arg(maxAttempts),
                    QStringLiteral("error"));
        logError(QStringLiteral("stream"), QStringLiteral("reconnect limit reached (%1): %2")
                                              .arg(maxAttempts).arg(m_streamError));
        emit stateChanged();
        emit statsChanged();
        return;
    }
    ++m_streamReconnectAttempt;
    m_streamReconnecting = true;
    m_streamState = QStringLiteral("Reconnecting");
    const int shift = std::min(std::max(0, m_streamReconnectAttempt - 1), 6);
    qint64 delay = qint64(m_settings.stream.reconnectInitialDelayMs) * (qint64(1) << shift);
    delay = std::min<qint64>(delay, std::max(250, m_settings.stream.reconnectMaxDelayMs));
    showMessage(QStringLiteral("Stream connection lost: %1. Reconnecting in %2 s (attempt %3/%4).")
                    .arg(m_streamError).arg(double(delay) / 1000.0, 0, 'f', 1)
                    .arg(m_streamReconnectAttempt).arg(maxAttempts),
                QStringLiteral("warning"));
    logWarn(QStringLiteral("stream"), QStringLiteral("connection problem (%1): %2; attempt %3/%4 in %5 ms")
                                         .arg(kind, m_streamError).arg(m_streamReconnectAttempt)
                                         .arg(maxAttempts).arg(delay));
    m_streamReconnectTimer.start(int(delay));
    emit stateChanged();
    emit statsChanged();
}

void AppController::applyAutoBitrate(int targetKbps, const QString &reason)
{
    if (!m_streamer || m_streamBitrateRestart || m_streamUserStopping)
        return;
    m_streamAutoTargetKbps = targetKbps;
    m_streamBitrateRestart = true;
    m_streamState = QStringLiteral("Adjusting bitrate");
    logInfo(QStringLiteral("stream"),
            QStringLiteral("automatic bitrate -> %1 kbit/s (%2)").arg(targetKbps).arg(reason));
    showMessage(QStringLiteral("Automatic bitrate adjusted to %1 kbit/s (%2).")
                    .arg(targetKbps).arg(reason), QStringLiteral("info"));
    emit stateChanged();
    m_stoppingStreaming = true;
    m_streamer->stop();
    m_stoppingStreaming = false;
}

void AppController::startStreamerInternal()
{
    if (m_streamer)
        return;
    if (!m_capture.running()) {
        handleStreamStartFailure(QStringLiteral("The capture source is not running."));
        return;
    }
    AppSettings snapshot = m_settings;
    if (snapshot.streamingVideo.mode == BitrateMode::Auto) {
        const int minK = StreamSupport::autoBitrateMinFor(snapshot.stream);
        int maxK = StreamSupport::autoBitrateMaxFor(snapshot.stream);
        if (snapshot.stream.autoBitrateMaxKbps > 0 && snapshot.stream.autoBitrateMaxKbps < minK)
            maxK = minK;
        const int initial = m_streamAutoTargetKbps > 0 ? m_streamAutoTargetKbps
                                                       : StreamSupport::targetKbpsFor(snapshot);
        const int target = std::clamp(initial, minK, std::max(minK, maxK));
        m_streamAutoTargetKbps = target;
        snapshot.streamingVideo.mode = BitrateMode::Cbr;
        snapshot.streamingVideo.bitrateKbps = target;
        snapshot.streamingVideo.minBitrateKbps = 0;
        snapshot.streamingVideo.maxBitrateKbps = 0;
    }
    auto *session = new MediaSession(MediaSession::Mode::Stream, &m_capture, &m_audio, this);
    connect(session, &MediaSession::finished, this, [this, session](bool ok, const QString &message) {
        if (m_streamer == session)
            m_streamer = nullptr;
        session->deleteLater();
        if (m_streamBitrateRestart) {
            m_streamBitrateRestart = false;
            m_streamState = QStringLiteral("Connecting");
            emit stateChanged();
            emit statsChanged();
            QTimer::singleShot(0, this, [this]() {
                if (!m_streamUserStopping && !m_streamer)
                    startStreamerInternal();
            });
            return;
        }
        if (m_streamUserStopping) {
            m_streamUserStopping = false;
            m_streamReconnecting = false;
            m_streamReconnectTimer.stop();
            m_streamReconnectAttempt = 0;
            m_streamAutoTargetKbps = 0;
            m_streamAdaptiveActive = false;
            m_streamError.clear();
            m_streamErrorKind.clear();
            m_streamState = QStringLiteral("Offline");
            showMessage(QStringLiteral("Stream stopped"), QStringLiteral("info"));
            logInfo(QStringLiteral("stream"), QStringLiteral("stopped"));
            emit stateChanged();
            emit statsChanged();
            return;
        }
        const QString err = (!ok && !message.trimmed().isEmpty())
                                ? message
                                : QStringLiteral("The streaming connection was closed unexpectedly.");
        const QString clean = redactStreamText(err);
        const QString kind = StreamSupport::classifyError(clean);
        m_streamError = clean;
        m_streamErrorKind = kind;
        recordStreamError(clean, kind);
        scheduleStreamReconnect(clean);
    });
    connect(session, &MediaSession::statsChanged, this, [this]() { emit stateChanged(); });
    m_stoppingStreaming = true;
    QString error;
    const bool started = session->start(snapshot, &error);
    m_stoppingStreaming = false;
    if (!started) {
        delete session;
        handleStreamStartFailure(error.isEmpty() ? QStringLiteral("The stream could not start.") : error);
        return;
    }
    m_streamer = session;
    m_streamReconnectTimer.stop();
    m_streamReconnecting = false;
    m_streamState = QStringLiteral("Live");
    m_streamError.clear();
    m_streamErrorKind.clear();
    m_streamLiveSinceMs = streamMonoMs();
    m_streamLastBitrateSampleMs = m_streamLiveSinceMs;
    m_streamLastNetDrops = 0;
    m_streamLastEncoderLag = 0;
    if (m_settings.streamingVideo.mode == BitrateMode::Auto) {
        if (!m_streamAdaptiveActive) {
            m_adaptive.reset(m_streamAutoTargetKbps, StreamSupport::autoBitrateMinFor(snapshot.stream),
                             StreamSupport::autoBitrateMaxFor(snapshot.stream));
            m_streamAdaptiveActive = true;
        }
    }
    const bool wasReconnect = m_streamReconnectAttempt > 0;
    showMessage(wasReconnect ? QStringLiteral("Stream reconnected") : QStringLiteral("Stream is live"),
                QStringLiteral("success"));
    logInfo(QStringLiteral("stream"),
            QStringLiteral("live (%1) at %2x%3 %4 FPS, target %5 kbit/s, encoder %6")
                .arg(streamDestinationName()).arg(snapshot.streamingVideo.width)
                .arg(snapshot.streamingVideo.height).arg(snapshot.streamingVideo.fps)
                .arg(snapshot.streamingVideo.bitrateKbps).arg(session->stats().encoder));
    emit stateChanged();
    emit statsChanged();
}

void AppController::stopStreaming()
{
    m_vrResumeStreaming = false;
    const bool wasReconnecting = m_streamReconnecting || m_streamReconnectTimer.isActive();
    m_streamUserStopping = true;
    m_streamBitrateRestart = false;
    m_streamReconnectTimer.stop();
    m_streamReconnecting = false;
    m_pendingStream = false;
    if (m_streamer) {
        m_stoppingStreaming = true;
        m_streamer->stop();
        m_stoppingStreaming = false;
        // The finished handler normally resets the flag; be defensive when a
        // session ended before it could emit.
        if (!m_streamer && m_streamUserStopping) {
            m_streamUserStopping = false;
            m_streamState = QStringLiteral("Offline");
            m_streamReconnectAttempt = 0;
            m_streamAutoTargetKbps = 0;
            m_streamAdaptiveActive = false;
            m_streamError.clear();
            m_streamErrorKind.clear();
        }
        emit stateChanged();
        emit statsChanged();
        return;
    }
    m_streamUserStopping = false;
    m_streamReconnectAttempt = 0;
    m_streamAutoTargetKbps = 0;
    m_streamAdaptiveActive = false;
    if (m_streamState != QStringLiteral("Error"))
        m_streamState = QStringLiteral("Offline");
    m_streamError.clear();
    m_streamErrorKind.clear();
    if (wasReconnecting)
        showMessage(QStringLiteral("Reconnection cancelled"), QStringLiteral("info"));
    emit stateChanged();
    emit statsChanged();
}

void AppController::toggleStreaming()
{
    if (m_streamer || m_streamReconnecting || m_pendingStream)
        stopStreaming();
    else
        startStreaming();
}

OutputAssessment AppController::outputAssessmentFor(const AppSettings &settings,
                                                    bool requireStreamKey) const
{
    ResourceSnapshot resources;
    resources.monitorAvailable = true;
    resources.cpuPercent = m_monitor.cpuPercent();
    resources.memoryPercent = m_monitor.memoryPercent();
    resources.memoryUsedMb = m_monitor.memoryUsedMb();
    resources.memoryTotalMb = m_monitor.memoryTotalMb();
    resources.gpuAvailable = m_monitor.gpuAvailable();
    resources.gpuPercent = m_monitor.gpuPercent();
    resources.gpuMemoryUsedMb = m_monitor.gpuMemoryUsedMb();
    resources.gpuMemoryTotalMb = m_monitor.gpuMemoryTotalMb();
    resources.gpuEncoderPercent = m_monitor.gpuEncoderPercent();
    const HardwareCaps &caps = m_capsReady ? m_caps : HardwareCaps::cached();
    const qint64 free = settings.recordingsDir == m_settings.recordingsDir ? diskFreeBytes() : -1;
    return assessOutputs(settings, caps, free, requireStreamKey, resources);
}

QVariantMap AppController::assessOutputsFor(const AppSettings &settings, bool requireStreamKey) const
{
    return outputAssessmentFor(settings, requireStreamKey).toJson().toVariantMap();
}

void AppController::refreshOutputAssessment()
{
    QVariantMap next;
    if (!m_capsReady) {
        next.insert(QStringLiteral("recording_supported"), false);
        next.insert(QStringLiteral("streaming_supported"), false);
        next.insert(QStringLiteral("supported"), false);
        next.insert(QStringLiteral("both_ready"), false);
        next.insert(QStringLiteral("likely_reliable"), false);
        next.insert(QStringLiteral("confidence"), QStringLiteral("detecting"));
        next.insert(QStringLiteral("summary"), QStringLiteral("Checking hardware encoder capabilities..."));
        next.insert(QStringLiteral("warnings"), QVariantList{});
        next.insert(QStringLiteral("recommendations"), QVariantList{});
        next.insert(QStringLiteral("limitations"), QVariantList{});
    } else {
        next = outputAssessmentFor(m_settings, false).toJson().toVariantMap();
    }
    if (next != m_outputAssessment) {
        m_outputAssessment = next;
        emit assessmentChanged();
    }
}

QVariantMap AppController::applyRecordingProfile(const QString &idOrName)
{
    auto fail = [](const QString &message) {
        return QVariantMap{{QStringLiteral("ok"), false}, {QStringLiteral("error"), message}};
    };
    if (m_recorder) {
        return fail(QStringLiteral("Stop recording before switching the recording profile. "
                                   "Streaming can keep running."));
    }
    if (!m_capsReady)
        return fail(QStringLiteral("Hardware capabilities are still being detected. Try again in a moment."));
    QString needle = idOrName.trimmed();
    if (needle.compare(QStringLiteral("1080p Recording"), Qt::CaseInsensitive) == 0)
        needle = QStringLiteral("rec-1080p60");
    else if (needle.compare(QStringLiteral("4K Recording"), Qt::CaseInsensitive) == 0
             || needle.compare(QStringLiteral("High Quality Recording"), Qt::CaseInsensitive) == 0)
        needle = QStringLiteral("rec-4k60-hevc");
    const VideoPreset *preset = findVideoPreset(m_settings.customPresets, needle);
    if (!preset) {
        static const QVector<VideoPreset> built = builtInRecordingProfiles();
        for (const VideoPreset &p : built) {
            if (p.id.compare(needle, Qt::CaseInsensitive) == 0
                || p.name.compare(needle, Qt::CaseInsensitive) == 0) {
                preset = &p;
                break;
            }
        }
    }
    if (!preset) {
        static const QVector<VideoPreset> legacy = builtInVideoPresets();
        for (const VideoPreset &p : legacy) {
            if (p.id.compare(needle, Qt::CaseInsensitive) == 0
                || p.name.compare(needle, Qt::CaseInsensitive) == 0) {
                preset = &p;
                break;
            }
        }
    }
    if (!preset)
        return fail(QStringLiteral("Recording profile not found: %1").arg(idOrName));
    QString error;
    QStringList warnings;
    if (!validateRecordingVideo(preset->video, m_caps, &error, &warnings))
        return QVariantMap{{QStringLiteral("ok"), false}, {QStringLiteral("error"), error},
                           {QStringLiteral("name"), preset->name},
                           {QStringLiteral("warnings"), QVariantList(warnings.begin(), warnings.end())}};
    m_settings.recordingVideo = preset->video;
    m_recordingVideo->refreshDerived();
    markDirty();
    emit presetsChanged();
    emit stateChanged();
    logInfo(QStringLiteral("outputs"), QStringLiteral("recording profile applied: %1").arg(preset->name));
    return QVariantMap{{QStringLiteral("ok"), true},
                       {QStringLiteral("id"), preset->id},
                       {QStringLiteral("name"), preset->name},
                       {QStringLiteral("builtin"), preset->builtin},
                       {QStringLiteral("warnings"), QVariantList(warnings.begin(), warnings.end())}};
}

QVariantMap AppController::applyCombinedProfile(const QString &idOrName)
{
    auto fail = [](const QString &message) {
        return QVariantMap{{QStringLiteral("ok"), false}, {QStringLiteral("error"), message}};
    };
    if (m_recorder || m_streamer || m_streamReconnecting || m_pendingRecord || m_pendingStream)
        return fail(QStringLiteral("Stop recording and streaming before applying a combined profile."));
    const CombinedProfile *profile = findCombinedProfile(idOrName);
    if (!profile)
        return fail(QStringLiteral("Combined profile not found: %1").arg(idOrName));
    if (!m_capsReady)
        return fail(QStringLiteral("Hardware capabilities are still being detected. Try again in a moment."));

    const VideoPreset *recPreset = nullptr;
    static const QVector<VideoPreset> builtRec = builtInRecordingProfiles();
    for (const VideoPreset &p : builtRec) {
        if (p.id.compare(profile->recordingProfileId, Qt::CaseInsensitive) == 0) {
            recPreset = &p;
            break;
        }
    }
    if (!recPreset)
        recPreset = findVideoPreset(m_settings.customPresets, profile->recordingProfileId);
    const VideoPreset *streamPreset = findStreamPreset(m_settings.customStreamPresets,
                                                       profile->streamingProfileId);
    if (!streamPreset)
        streamPreset = [&profile]() -> const VideoPreset * {
            static const QVector<VideoPreset> built = builtInStreamPresets();
            for (const VideoPreset &p : built)
                if (p.id == profile->streamingProfileId)
                    return &p;
            return nullptr;
        }();
    if (!recPreset || !streamPreset)
        return fail(QStringLiteral("The combined profile refers to a missing recording or streaming profile."));

    AppSettings candidate = m_settings;
    candidate.recordingVideo = recPreset->video;
    candidate.streamingVideo = streamPreset->video;
    if (profile->configureVr) {
        candidate.vr.enabled = true;
        candidate.vr.autoSwitch = true;
        candidate.vr.video = recPreset->video;
        candidate.vr.profileName = profile->name;
    }
    if (profile->configureAudio) {
        candidate.recordingAudio.micEnabled = true;
        candidate.recordingAudio.desktopEnabled = profile->desktopAudioEnabled;
        candidate.recordingAudio.micMuted = false;
        applyOutputAudioAppRules(candidate.recordingAudio, profile->recordingAppsIncluded,
                                 profile->recordingAppsExcluded);
        candidate.streamingAudio.micEnabled = true;
        candidate.streamingAudio.desktopEnabled = profile->desktopAudioEnabled;
        candidate.streamingAudio.micMuted = false;
        applyOutputAudioAppRules(candidate.streamingAudio, profile->streamingAppsIncluded,
                                 profile->streamingAppsExcluded);
    }
    if (profile->configureDestination) {
        for (const StreamDestination &d : candidate.stream.destinations) {
            if (d.provider == profile->provider) {
                candidate.stream.activeDestinationId = d.id;
                syncStreamFromActive(candidate.stream);
                break;
            }
        }
    }

    QString error;
    QStringList warnings;
    if (!validateRecordingVideo(candidate.recordingVideo, m_caps, &error, &warnings))
        return fail(error);
    QString audioError;
    if (!validateAudioQuality(candidate.recordingAudio, true, &audioError))
        return fail(QStringLiteral("Recording audio: %1").arg(audioError));
    QString streamError;
    QStringList streamWarnings;
    if (!StreamSupport::validateStream(candidate, m_caps, false, &streamError, &streamWarnings))
        return fail(streamError);
    warnings.append(streamWarnings);
    candidate.sanitize();
    m_settings = candidate;
    setLogSecrets(streamLogSecrets(m_settings));
    m_recordingVideo->refreshDerived();
    m_streamingVideo->refreshDerived();
    m_vrVideo->refreshDerived();
    m_recordingAudio->refreshDerived();
    m_streamingAudio->refreshDerived();
    m_stream->refreshDerived();
    m_vr->refreshDerived();
    m_general->refreshDerived();
    syncAudioProfiles();
    m_audioApps->refresh();
    markDirty();
    saveNow();
    emit presetsChanged();
    emit stateChanged();
    logInfo(QStringLiteral("outputs"), QStringLiteral("combined profile applied: %1").arg(profile->name));
    return QVariantMap{{QStringLiteral("ok"), true},
                       {QStringLiteral("id"), profile->id},
                       {QStringLiteral("name"), profile->name},
                       {QStringLiteral("recording_profile"), recPreset->name},
                       {QStringLiteral("streaming_profile"), streamPreset->name},
                       {QStringLiteral("warnings"), QVariantList(warnings.begin(), warnings.end())}};
}

QVariantMap AppController::startRecordingAndStreaming()
{
    const bool recWas = isRecording() || m_pendingRecord;
    const bool streamWas = isStreaming() || m_streamReconnecting || m_pendingStream;
    const bool wantRec = !recWas;
    const bool wantStream = !streamWas;
    const OutputAssessment pre = outputAssessmentFor(m_settings, false);
    for (const QString &w : pre.warnings)
        logWarn(QStringLiteral("outputs"), w);

    if (wantRec)
        startRecording();
    if (wantStream && !m_streamReconnecting)
        startStreaming();

    const bool recActive = isRecording();
    const bool streamActive = isStreaming();
    const bool recPending = m_pendingRecord;
    const bool streamPending = m_pendingStream || m_streamReconnecting;
    QVariantMap recOut;
    recOut.insert(QStringLiteral("requested"), wantRec);
    recOut.insert(QStringLiteral("already_active"), recWas && recActive);
    recOut.insert(QStringLiteral("started"), recActive);
    recOut.insert(QStringLiteral("active"), recActive);
    recOut.insert(QStringLiteral("pending"), recPending);
    recOut.insert(QStringLiteral("error"), m_recordingError);
    recOut.insert(QStringLiteral("error_kind"), m_recordingErrorKind);
    QVariantMap streamOut;
    streamOut.insert(QStringLiteral("requested"), wantStream);
    streamOut.insert(QStringLiteral("already_active"), streamWas && streamActive);
    streamOut.insert(QStringLiteral("started"), streamActive);
    streamOut.insert(QStringLiteral("active"), streamActive);
    streamOut.insert(QStringLiteral("pending"), streamPending);
    streamOut.insert(QStringLiteral("state"), m_streamState);
    streamOut.insert(QStringLiteral("error"), m_streamError);
    streamOut.insert(QStringLiteral("error_kind"), m_streamErrorKind);
    const bool bothStarted = recActive && streamActive;
    const bool bothPending = (recPending || recActive) && (streamPending || streamActive);

    QString detail;
    if (!recActive && !recPending) {
        detail = m_recordingError.isEmpty() ? QStringLiteral("Recording did not start.")
                                            : QStringLiteral("Recording failed: %1").arg(m_recordingError);
    }
    if (!streamActive && !streamPending) {
        const QString s = m_streamError.isEmpty() ? QStringLiteral("Streaming did not start.")
                                                  : QStringLiteral("Streaming failed: %1").arg(m_streamError);
        detail += (detail.isEmpty() ? QString() : QStringLiteral(" ")) + s;
    }
    if (!detail.isEmpty())
        showMessage(redactStreamText(detail), QStringLiteral("error"));
    else if (bothStarted && !pre.warnings.isEmpty())
        showMessage(QStringLiteral("Recording and streaming are active. Warning: %1")
                        .arg(pre.warnings.first()), QStringLiteral("warning"));
    else if (bothStarted)
        showMessage(QStringLiteral("Recording and streaming are active"), QStringLiteral("success"));

    refreshOutputAssessment();
    emit stateChanged();
    QVariantMap out;
    out.insert(QStringLiteral("both_started"), bothStarted);
    out.insert(QStringLiteral("both_active"), bothStarted);
    out.insert(QStringLiteral("starting"), !bothStarted && bothPending);
    out.insert(QStringLiteral("recording"), recOut);
    out.insert(QStringLiteral("streaming"), streamOut);
    out.insert(QStringLiteral("preflight"), pre.toJson().toVariantMap());
    return out;
}

void AppController::chooseCaptureSource(int kind)
{
    if (m_recorder || m_streamer) {
        showMessage(QStringLiteral("Stop recording and streaming before changing the source."),
                    QStringLiteral("error"));
        return;
    }
    const CaptureKind ck = CaptureKind(std::clamp(kind, 0, 4));
    if (ck == CaptureKind::TestPattern) {
        m_settings.vr.enabled = false;
        useTestPattern();
        return;
    }
    if (ck == CaptureKind::PipeWireNode) {
        m_settings.vr.enabled = false;
        m_settings.recordingSource.kind = ck;
        m_settings.recordingSource.label = kindLabel(ck);
        markDirty();
        emit captureChanged();
        return;
    }
    m_requestedKind = ck;
    m_previousKind = m_settings.recordingSource.kind;
    if (ck == CaptureKind::VrMirror) {
        // A new VR mirror pick replaces the old token.
        m_settings.vr.mirror.restoreToken.clear();
        m_settings.vr.mirror.kind = CaptureKind::VrMirror;
        m_settings.vr.mirror.label = kindLabel(ck);
        m_settings.vr.enabled = true;
    } else {
        // Picking a desktop or window source explicitly switches back to the
        // desktop recording configuration.
        m_settings.vr.enabled = false;
        m_settings.recordingSource.kind = ck;
        m_settings.recordingSource.restoreToken.clear();
        m_settings.recordingSource.label = kindLabel(ck);
    }
    markDirty();
    m_capture.stop();
    m_capture.clearSinks();
    QString error;
    int width = 1920, height = 1080, fps = 60;
    captureTarget(&width, &height, &fps);
    SourceSettings target;
    target.kind = ck;
    const bool cursor = m_settings.recordingVideo.recordCursor;
    if (!m_capture.start(target, width, height, fps, cursor)) {
        showMessage(error, QStringLiteral("error"));
        return;
    }
    m_captureRequestedWidth = width;
    m_captureRequestedHeight = height;
    m_captureRequestedFps = fps;
    m_captureRequestedCursor = cursor;
    emit captureChanged();
    emit stateChanged();
}

void AppController::useTestPattern()
{
    if (m_recorder || m_streamer) {
        showMessage(QStringLiteral("Stop recording and streaming before changing the source."),
                    QStringLiteral("error"));
        return;
    }
    m_settings.recordingSource.kind = CaptureKind::TestPattern;
    m_settings.recordingSource.restoreToken.clear();
    m_settings.recordingSource.label = QStringLiteral("Test pattern");
    markDirty();
    m_capture.stop();
    SourceSettings src;
    src.kind = CaptureKind::TestPattern;
    int width = 1920, height = 1080, fps = 60;
    captureTarget(&width, &height, &fps);
    QString error;
    const bool cursor = m_settings.recordingVideo.recordCursor;
    if (!m_capture.start(src, width, height, fps, cursor)) {
        showMessage(error, QStringLiteral("error"));
        return;
    }
    m_captureRequestedWidth = width;
    m_captureRequestedHeight = height;
    m_captureRequestedFps = fps;
    m_captureRequestedCursor = cursor;
    showMessage(QStringLiteral("Test pattern active. You can record without a permission dialog."),
                QStringLiteral("info"));
    emit captureChanged();
}

void AppController::setCustomPipeWireNode(const QString &node)
{
    m_settings.recordingSource.kind = CaptureKind::PipeWireNode;
    m_settings.recordingSource.pipewireNode = node;
    m_settings.recordingSource.label = node.isEmpty()
                                           ? QStringLiteral("PipeWire node")
                                           : QStringLiteral("PipeWire node %1").arg(node);
    markDirty();
    if (m_capture.running())
        m_capture.stop();
    SourceSettings src = m_settings.recordingSource;
    int width = 1920, height = 1080, fps = 60;
    captureTarget(&width, &height, &fps);
    QString error;
    const bool cursor = m_settings.recordingVideo.recordCursor;
    if (!m_capture.start(src, width, height, fps, cursor))
        showMessage(error, QStringLiteral("error"));
    else {
        m_captureRequestedWidth = width;
        m_captureRequestedHeight = height;
        m_captureRequestedFps = fps;
        m_captureRequestedCursor = cursor;
    }
    emit captureChanged();
}

void AppController::captureVrMirror()
{
    chooseCaptureSource(int(CaptureKind::VrMirror));
}

bool AppController::discoverVrMirror()
{
    m_vrManager.refresh();
    emit vrStatusChanged();
    return m_vrManager.vrActive();
}

void AppController::tick()
{
    if (m_capture.running()) {
        const quint64 version = m_capture.previewVersion();
        if (version != m_lastPreviewVersion) {
            m_lastPreviewVersion = version;
            ++m_previewToken;
            emit previewChanged();
        }
    }

    updateMeters();

    if (m_recorder && !m_recorder->isRunning() && !m_stoppingRecording) {
        m_stoppingRecording = true;
        m_recorder->stop();
        m_stoppingRecording = false;
    }
    if (m_streamer && !m_streamer->isRunning() && !m_stoppingStreaming) {
        m_stoppingStreaming = true;
        m_streamer->stop();
        m_stoppingStreaming = false;
    }
    updateStats();
}

void AppController::updateMeters()
{
    auto levelsFor = [this](const AudioProfile &profile) {
        double mic = 0.0;
        if (profile.micEnabled && !profile.micNode.isEmpty())
            mic = m_audio.channelLevel(QStringLiteral("mic:") + profile.micNode);
        double desktop = 0.0;
        if (profile.desktopEnabled) {
            const QString sink = profile.desktopSink.isEmpty() ? m_audio.defaultSinkNode()
                                                              : profile.desktopSink;
            desktop = m_audio.channelLevel(QStringLiteral("desktop:") + sink);
        }
        double apps = 0.0;
        for (const QString &key : m_audio.channelKeys()) {
            if (key.startsWith(QStringLiteral("app:")))
                apps = std::max(apps, double(m_audio.channelLevel(key)));
        }
        return std::array<double, 3>{mic, desktop, apps};
    };
    const auto rec = levelsFor(m_settings.recordingAudio);
    const auto stream = levelsFor(m_settings.streamingAudio);
    if (std::abs(rec[0] - m_micLevel) > 0.005 || std::abs(rec[1] - m_desktopLevel) > 0.005
        || std::abs(rec[2] - m_appsLevel) > 0.005
        || std::abs(stream[0] - m_streamingMicLevel) > 0.005
        || std::abs(stream[1] - m_streamingDesktopLevel) > 0.005
        || std::abs(stream[2] - m_streamingAppsLevel) > 0.005) {
        m_micLevel = rec[0];
        m_desktopLevel = rec[1];
        m_appsLevel = rec[2];
        m_streamingMicLevel = stream[0];
        m_streamingDesktopLevel = stream[1];
        m_streamingAppsLevel = stream[2];
        emit metersChanged();
    }
    m_audioApps->updateMeters();
}

void AppController::updateStats()
{
    bool changed = false;
    if (m_recorder) {
        const auto s = m_recorder->stats();
        const QString time = humanDuration(s.durationMs / 1000);
        const QString size = humanBytes(s.bytes);
        const int recKbps = s.totalKbps > 0 ? s.totalKbps : s.videoKbps;
        const QString bitrate = recKbps > 0 ? humanBitrate(recKbps) : QStringLiteral("--");
        const QString fps = QString::number(s.fps, 'f', 1);
        const qint64 now = streamMonoMs();
        if (m_lastRecordingSampleMs <= 0) {
            m_lastRecordingSampleMs = now;
            m_lastRecordingBytes = s.bytes;
        } else if (now - m_lastRecordingSampleMs >= 500) {
            const qint64 dt = std::max<qint64>(1, now - m_lastRecordingSampleMs);
            const qint64 delta = std::max<qint64>(0, s.bytes - m_lastRecordingBytes);
            const int writeKbps = int(std::lround(double(delta) * 8.0 / double(dt)));
            if (writeKbps != m_recordingDiskWriteKbps)
                changed = true;
            m_recordingDiskWriteKbps = writeKbps;
            m_lastRecordingBytes = s.bytes;
            m_lastRecordingSampleMs = now;
        }
        if (time != m_recordingTime || size != m_recordingSize || bitrate != m_recordingBitrate
            || fps != m_recordingFps || s.droppedFrames != m_recordingDropped
            || s.encoder != m_recordingEncoder) {
            m_recordingTime = time;
            m_recordingSize = size;
            m_recordingBitrate = bitrate;
            m_recordingFps = fps;
            m_recordingDropped = s.droppedFrames;
            m_recordingEncoder = s.encoder;
            changed = true;
        }
    } else {
        if (m_recordingDiskWriteKbps != 0) {
            m_recordingDiskWriteKbps = 0;
            m_lastRecordingBytes = 0;
            m_lastRecordingSampleMs = 0;
            changed = true;
        }
        if (m_recordingTime != QStringLiteral("00:00:00")) {
            m_recordingTime = QStringLiteral("00:00:00");
            m_recordingSize = QStringLiteral("0 B");
            m_recordingBitrate = QStringLiteral("--");
            m_recordingFps = QStringLiteral("0");
            m_recordingDropped = 0;
            m_recordingEncoder.clear();
            changed = true;
        }
    }
    if (m_streamer) {
        const auto s = m_streamer->stats();
        const bool running = m_streamer->isRunning();
        const QString time = humanDuration(s.durationMs / 1000);
        const QString bitrate = s.totalKbps > 0 ? humanBitrate(s.totalKbps)
                               : s.videoKbps > 0 ? humanBitrate(s.videoKbps) : QStringLiteral("--");
        const QString state = running ? (s.state.isEmpty() ? QStringLiteral("Live") : s.state)
                                      : QStringLiteral("Error");
        const bool audioActive = (m_streamingMicLevel > 0.004 || m_streamingDesktopLevel > 0.007
                                  || m_streamingAppsLevel > 0.007)
                                 && !(m_settings.streamingAudio.micMuted && m_settings.streamingAudio.desktopMuted
                                      && m_settings.streamingAudio.appsMuted);
        const int upload = int(std::lround(s.uploadKbps));
        if (time != m_streamTime || bitrate != m_streamBitrate
            || s.droppedFrames != m_streamDropped || state != m_streamState
            || s.encoder != m_streamEncoder || s.targetKbps != m_streamTargetKbps
            || s.totalKbps != m_streamCurrentKbps || upload != m_streamUploadKbps
            || std::abs(s.networkStability - m_streamStability) > 1.0
            || s.networkDroppedFrames != m_streamNetworkDropped
            || s.encoderDroppedFrames != m_streamEncoderDropped
            || s.captureDroppedFrames != m_streamCaptureDropped
            || s.encoderLagFrames != m_streamEncoderLag
            || std::abs(s.encodeMs - m_streamEncodeMs) > 0.5
            || std::abs(s.fps - m_streamFps) > 0.1
            || audioActive != m_streamAudioActive) {
            changed = true;
        }
        m_streamTime = time;
        m_streamBitrate = bitrate;
        m_streamDropped = s.droppedFrames;
        m_streamState = state;
        m_streamEncoder = s.encoder;
        m_streamTargetKbps = s.targetKbps > 0 ? s.targetKbps
                                             : (m_settings.streamingVideo.mode == BitrateMode::Auto
                                                    ? m_streamAutoTargetKbps : s.targetKbps);
        m_streamCurrentKbps = s.totalKbps;
        m_streamUploadKbps = upload;
        m_streamStability = s.networkStability;
        m_streamNetworkDropped = s.networkDroppedFrames;
        m_streamEncoderDropped = s.encoderDroppedFrames;
        m_streamCaptureDropped = s.captureDroppedFrames;
        m_streamEncoderLag = s.encoderLagFrames;
        m_streamEncodeMs = s.encodeMs;
        m_streamFps = s.fps;
        m_streamAudioActive = audioActive;
        if (!s.error.isEmpty() && running) {
            const QString clean = redactStreamText(s.error);
            if (clean != m_streamError) {
                m_streamError = clean;
                m_streamErrorKind = s.errorKind.isEmpty() ? StreamSupport::classifyError(clean)
                                                           : s.errorKind;
                changed = true;
            }
        }
        const qint64 now = streamMonoMs();
        if (running && m_streamReconnectAttempt > 0 && m_streamLiveSinceMs > 0
            && now - m_streamLiveSinceMs >= 5000) {
            m_streamReconnectAttempt = 0;
            changed = true;
        }
        if (running && m_settings.streamingVideo.mode == BitrateMode::Auto
            && m_streamAutoTargetKbps > 0 && !m_streamBitrateRestart
            && s.durationMs >= 4000 && now - m_streamLastBitrateSampleMs >= 1000) {
            m_streamLastBitrateSampleMs = now;
            AdaptiveBitrate::Sample sample;
            const int videoKbps = s.videoKbps;
            sample.uploadKbps = videoKbps > 0 ? double(videoKbps + s.audioKbps) : s.uploadKbps;
            const double target = s.targetKbps > 0 ? double(s.targetKbps)
                                                   : double(m_streamAutoTargetKbps);
            sample.targetKbps = target;
            sample.writeMs = s.writeMs;
            sample.stability = s.networkStability;
            sample.networkDropsDelta = std::max(0, s.networkDroppedFrames - m_streamLastNetDrops);
            sample.encoderLagDelta = std::max(0, s.encoderLagFrames - m_streamLastEncoderLag);
            sample.frameIntervalMs = 1000.0 / std::max(1, m_settings.streamingVideo.fps);
            sample.encoderAtTarget = videoKbps >= target * 0.7;
            m_streamLastNetDrops = s.networkDroppedFrames;
            m_streamLastEncoderLag = s.encoderLagFrames;
            const AdaptiveBitrate::Decision decision = m_adaptive.addSample(sample, now);
            if (decision.changed) {
                if (changed)
                    emit statsChanged();
                applyAutoBitrate(decision.targetKbps, decision.reason);
                return;
            }
        }
    } else {
        const int zeroTarget = 0;
        if (m_streamTime != QStringLiteral("00:00:00") || m_streamBitrate != QStringLiteral("--")
            || m_streamDropped != 0 || m_streamTargetKbps != zeroTarget
            || m_streamCurrentKbps != zeroTarget || m_streamUploadKbps != zeroTarget
            || m_streamNetworkDropped != 0 || m_streamEncoderDropped != 0
            || m_streamCaptureDropped != 0 || m_streamEncoderLag != 0
            || m_streamFps != 0.0 || m_streamEncodeMs != 0.0
            || std::abs(m_streamStability - 100.0) > 0.01 || m_streamAudioActive) {
            changed = true;
        }
        m_streamTime = QStringLiteral("00:00:00");
        m_streamBitrate = QStringLiteral("--");
        m_streamDropped = 0;
        m_streamTargetKbps = 0;
        m_streamCurrentKbps = 0;
        m_streamUploadKbps = 0;
        m_streamStability = 100.0;
        m_streamNetworkDropped = 0;
        m_streamEncoderDropped = 0;
        m_streamCaptureDropped = 0;
        m_streamEncoderLag = 0;
        m_streamEncodeMs = 0.0;
        m_streamFps = 0.0;
        m_streamAudioActive = false;
        if (m_streamState == QStringLiteral("Live") || m_streamState == QStringLiteral("Adjusting bitrate")
            || (m_streamState == QStringLiteral("Connecting") && !m_pendingStream && !m_streamReconnecting)) {
            m_streamState = QStringLiteral("Offline");
            changed = true;
        }
    }
    if (changed)
        emit statsChanged();
}

void AppController::onAudioNodesChanged()
{
    rebuildDevices();
    m_audioApps->refresh();
    if (!m_defaultsApplied && (!m_audio.sources().isEmpty() || !m_audio.sinks().isEmpty())) {
        m_defaultsApplied = true;
        if (m_settings.recordingAudio.micNode.isEmpty() && !m_audio.defaultSourceNode().isEmpty())
            m_settings.recordingAudio.micNode = m_audio.defaultSourceNode();
        if (m_settings.streamingAudio.micNode.isEmpty() && !m_audio.defaultSourceNode().isEmpty())
            m_settings.streamingAudio.micNode = m_audio.defaultSourceNode();
        if (m_settings.recordingAudio.desktopSink.isEmpty() && !m_audio.defaultSinkNode().isEmpty())
            m_settings.recordingAudio.desktopSink = m_audio.defaultSinkNode();
        if (m_settings.streamingAudio.desktopSink.isEmpty() && !m_audio.defaultSinkNode().isEmpty())
            m_settings.streamingAudio.desktopSink = m_audio.defaultSinkNode();
        markDirty();
        m_recordingAudio->refreshDerived();
        m_streamingAudio->refreshDerived();
    } else {
        syncAudioProfiles();
    }
    syncAudioProfiles();
    emit devicesChanged();
}

void AppController::rebuildDevices()
{
    auto fill = [](const AudioNodeInfo &n, bool isDefault) {
        QVariantMap m;
        m["value"] = n.nodeName;
        m["node"] = n.nodeName;
        m["label"] = n.displayName();
        m["description"] = n.label;
        m["isDefault"] = isDefault;
        m["sampleRate"] = n.sampleRate;
        m["channels"] = n.channels;
        m["connected"] = n.connected();
        m["virtual"] = n.isVirtual;
        m["mediaClass"] = n.mediaClass;
        return m;
    };
    m_micDevices.clear();
    m_micDeviceLabels.clear();
    m_micDeviceValues.clear();
    for (const AudioNodeInfo &n : m_audio.sources()) {
        const bool isDefault = n.nodeName == m_audio.defaultSourceNode();
        m_micDevices.append(fill(n, isDefault));
        m_micDeviceLabels.append(n.displayName() + (isDefault ? QStringLiteral("  (default)") : QString()));
        m_micDeviceValues.append(n.nodeName);
    }
    m_sinkDevices.clear();
    m_sinkDeviceLabels.clear();
    m_sinkDeviceValues.clear();
    for (const AudioNodeInfo &n : m_audio.sinks()) {
        const bool isDefault = n.nodeName == m_audio.defaultSinkNode();
        m_sinkDevices.append(fill(n, isDefault));
        m_sinkDeviceLabels.append(n.displayName() + (isDefault ? QStringLiteral("  (default)") : QString()));
        m_sinkDeviceValues.append(n.nodeName);
    }
}

QString AppController::audioWarning() const
{
    QStringList warnings;
    auto missingMic = [this](const AudioProfile &p, const QString &mix, QStringList &out) {
        if (!p.micEnabled || p.micNode.isEmpty())
            return;
        bool found = false;
        for (const AudioNodeInfo &n : m_audio.sources())
            if (n.nodeName == p.micNode)
                found = true;
        if (!found)
            out << QStringLiteral("%1 microphone is disconnected: %2")
                       .arg(mix, p.micLabel.isEmpty() ? p.micNode : p.micLabel);
    };
    auto missingSink = [this](const AudioProfile &p, const QString &mix, QStringList &out) {
        if (!p.desktopEnabled || p.desktopSink.isEmpty())
            return;
        bool found = false;
        for (const AudioNodeInfo &n : m_audio.sinks())
            if (n.nodeName == p.desktopSink)
                found = true;
        if (!found)
            out << QStringLiteral("%1 output is disconnected: %2").arg(mix, p.desktopSink);
    };
    missingMic(m_settings.recordingAudio, QStringLiteral("Recording"), warnings);
    missingMic(m_settings.streamingAudio, QStringLiteral("Streaming"), warnings);
    missingSink(m_settings.recordingAudio, QStringLiteral("Recording"), warnings);
    missingSink(m_settings.streamingAudio, QStringLiteral("Streaming"), warnings);
    return warnings.join(QStringLiteral(" · "));
}

QVariantList AppController::audioBusLevels(bool recording) const
{
    QVariantList out;
    const AudioProfileKind kind = recording ? AudioProfileKind::Recording : AudioProfileKind::Streaming;
    for (int t = 0; t < AudioEngine::kTracks; ++t)
        out.append(double(m_audio.busLevel(kind, t)));
    return out;
}

QStringList AppController::audioChannelKeys() const
{
    QStringList out;
    for (const QString &key : m_audio.channelKeys())
        out.append(key);
    return out;
}

double AppController::audioChannelLevel(const QString &key) const
{
    return double(m_audio.channelLevel(key));
}

bool AppController::setSystemDefaultAudioDevice(bool input, const QString &node, QString *error)
{
    const bool exists = input ? m_audio.findSource(node).id != 0 : m_audio.findSink(node).id != 0;
    if (!exists) {
        if (error)
            *error = input ? QStringLiteral("Audio input not found: %1").arg(node)
                           : QStringLiteral("Audio output not found: %1").arg(node);
        return false;
    }
    QProcess proc;
    proc.start(QStringLiteral("pactl"),
               {input ? QStringLiteral("set-default-source") : QStringLiteral("set-default-sink"),
                node});
    if (!proc.waitForFinished(1500) || proc.exitStatus() != QProcess::NormalExit
        || proc.exitCode() != 0) {
        if (error)
            *error = QStringLiteral("PipeWire rejected the default device change: %1")
                         .arg(QString::fromUtf8(proc.readAllStandardError()).trimmed());
        return false;
    }
    m_audio.refreshNow();
    rebuildDevices();
    emit devicesChanged();
    return true;
}

void AppController::refreshAudio()
{
    m_audio.refreshNow();
    m_audioApps->refresh();
    rebuildDevices();
    emit devicesChanged();
}

QStringList AppController::audioApplicationNames() const
{
    QStringList names;
    for (int i = 0; i < m_audioApps->count(); ++i) {
        const QModelIndex idx = m_audioApps->index(i, 0);
        const QString name = m_audioApps->data(idx, AudioAppModel::DisplayRole).toString();
        const QString app = m_audioApps->data(idx, AudioAppModel::AppNameRole).toString();
        const QString label = name.isEmpty() ? app : name;
        if (label.isEmpty())
            continue;
        bool seen = false;
        for (const QString &existing : names)
            if (existing.compare(label, Qt::CaseInsensitive) == 0)
                seen = true;
        if (!seen)
            names.append(label);
    }
    std::sort(names.begin(), names.end(), [](const QString &a, const QString &b) {
        return QString::compare(a, b, Qt::CaseInsensitive) < 0;
    });
    return names;
}

void AppController::setSystemDefaultAudio(const QString &kind, const QString &node)
{
    QString error;
    const bool input = kind.compare(QStringLiteral("input"), Qt::CaseInsensitive) == 0
                       && kind.compare(QStringLiteral("source"), Qt::CaseInsensitive) != 0;
    const bool isInput = kind.compare(QStringLiteral("input"), Qt::CaseInsensitive) == 0
                         || kind.compare(QStringLiteral("source"), Qt::CaseInsensitive) == 0;
    Q_UNUSED(input);
    if (!setSystemDefaultAudioDevice(isInput, node, &error))
        showMessage(error, QStringLiteral("error"));
    else
        showMessage(isInput ? QStringLiteral("System default input changed") : QStringLiteral("System default output changed"), QStringLiteral("info"));
}

QJsonObject AppController::handleOverlayRpc(const QString &method, const QJsonObject &params,
                                            QString *error)
{
    if (error)
        error->clear();
    auto fail = [error](const QString &message) {
        if (error)
            *error = message;
        return QJsonObject();
    };

    auto statusJson = [this]() {
        QJsonObject o;
        o.insert(QStringLiteral("available"), m_overlayWindow != nullptr);
        o.insert(QStringLiteral("visible"), m_overlayVisible);
        o.insert(QStringLiteral("open"), m_overlayWindow && m_overlayWindow->open());
        o.insert(QStringLiteral("window_mapped"), m_overlayWindow && m_overlayWindow->isShown());
        o.insert(QStringLiteral("enabled"), m_settings.overlay.enabled);
        o.insert(QStringLiteral("backend"), overlayBackend());
        o.insert(QStringLiteral("layer_shell"), m_overlayWindow && m_overlayWindow->layerShellActive());
        QScreen *statusTarget = overlayTargetScreen(nullptr);
        o.insert(QStringLiteral("monitor_index"),
                 statusTarget ? QGuiApplication::screens().indexOf(statusTarget) : -1);
        o.insert(QStringLiteral("monitor_name"), statusTarget ? statusTarget->name() : QString());
        o.insert(QStringLiteral("remember_monitor"), m_settings.overlay.rememberMonitor);
        o.insert(QStringLiteral("display_id"), m_settings.overlay.displayId);
        o.insert(QStringLiteral("display_name"), m_settings.overlay.displayConnector);
        o.insert(QStringLiteral("display_available"), overlayDisplayAvailable());
        o.insert(QStringLiteral("display_status_text"), overlayDisplayStatusText());
        o.insert(QStringLiteral("overlay_screen"), m_shownScreenName);
        o.insert(QStringLiteral("test_mode"), m_overlayTestMode);
        o.insert(QStringLiteral("hide_from_capture"), m_settings.overlay.hideFromCapture);
        o.insert(QStringLiteral("hide_from_capture_supported"), overlayHideFromCaptureSupported());
        o.insert(QStringLiteral("hide_from_capture_status"),
                 KWinCaptureRule::statusText(m_settings.overlay.hideFromCapture));
        o.insert(QStringLiteral("dim_opacity"), m_settings.overlay.dimOpacity);
        o.insert(QStringLiteral("shortcuts_backend"), shortcutBackend());
        o.insert(QStringLiteral("screenshots_dir"), m_settings.screenshotsDir);
        o.insert(QStringLiteral("status_text"), overlayStatusText());
        o.insert(QStringLiteral("recording"), isRecording());
        o.insert(QStringLiteral("recording_paused"), recordingPaused());
        o.insert(QStringLiteral("recording_time"), m_recordingTime);
        o.insert(QStringLiteral("recording_bitrate"), m_recordingBitrate);
        o.insert(QStringLiteral("recording_fps"), m_recordingFps);
        o.insert(QStringLiteral("recording_encoder"), m_recordingEncoder);
        o.insert(QStringLiteral("recording_error"), m_recordingError);
        o.insert(QStringLiteral("recording_error_kind"), m_recordingErrorKind);
        o.insert(QStringLiteral("streaming"), isStreaming());
        o.insert(QStringLiteral("both_active"), isRecording() && isStreaming());
        o.insert(QStringLiteral("stream_time"), m_streamTime);
        o.insert(QStringLiteral("stream_bitrate"), m_streamBitrate);
        o.insert(QStringLiteral("stream_state"), m_streamState);
        o.insert(QStringLiteral("stream_reconnecting"), m_streamReconnecting);
        o.insert(QStringLiteral("stream_reconnect_attempt"), m_streamReconnectAttempt);
        o.insert(QStringLiteral("stream_error"), m_streamError);
        o.insert(QStringLiteral("stream_destination"), streamDestinationName());
        o.insert(QStringLiteral("stream_time"), m_streamTime);
        o.insert(QStringLiteral("stream_bitrate"), m_streamBitrate);
        return o;
    };

    auto settingsJson = [this]() {
        QJsonObject o;
        o.insert(QStringLiteral("enabled"), m_settings.overlay.enabled);
        o.insert(QStringLiteral("toggle_overlay"), m_settings.overlay.toggleOverlay);
        o.insert(QStringLiteral("toggle_recording"), m_settings.overlay.toggleRecording);
        o.insert(QStringLiteral("toggle_streaming"), m_settings.overlay.toggleStreaming);
        o.insert(QStringLiteral("screenshot"), m_settings.overlay.screenshot);
        o.insert(QStringLiteral("toggle_replay"), m_settings.overlay.toggleReplay);
        o.insert(QStringLiteral("monitor_index"), m_settings.overlay.monitorIndex);
        o.insert(QStringLiteral("monitor_name"), m_settings.overlay.monitorName);
        o.insert(QStringLiteral("monitor_labels"), QJsonArray::fromVariantList(overlayMonitorLabels()));
        o.insert(QStringLiteral("remember_monitor"), m_settings.overlay.rememberMonitor);
        o.insert(QStringLiteral("display_id"), m_settings.overlay.displayId);
        o.insert(QStringLiteral("display_connector"), m_settings.overlay.displayConnector);
        o.insert(QStringLiteral("display_manufacturer"), m_settings.overlay.displayManufacturer);
        o.insert(QStringLiteral("display_model"), m_settings.overlay.displayModel);
        o.insert(QStringLiteral("display_serial"), m_settings.overlay.displaySerial);
        o.insert(QStringLiteral("display_labels"), QJsonArray::fromStringList(overlayDisplayLabels()));
        o.insert(QStringLiteral("display_ids"), QJsonArray::fromStringList(overlayDisplayIds()));
        o.insert(QStringLiteral("display_available"), overlayDisplayAvailable());
        o.insert(QStringLiteral("display_status_text"), overlayDisplayStatusText());
        o.insert(QStringLiteral("dim_opacity"), m_settings.overlay.dimOpacity);
        o.insert(QStringLiteral("overlay_scale"), m_settings.overlay.overlayScale);
        o.insert(QStringLiteral("show_replay"), m_settings.overlay.showReplay);
        o.insert(QStringLiteral("show_recording"), m_settings.overlay.showRecording);
        o.insert(QStringLiteral("show_streaming"), m_settings.overlay.showStreaming);
        o.insert(QStringLiteral("show_vr"), m_settings.overlay.showVr);
        o.insert(QStringLiteral("show_performance"), m_settings.overlay.showPerformance);
        o.insert(QStringLiteral("show_quick_actions"), m_settings.overlay.showQuickActions);
        o.insert(QStringLiteral("show_profile_selector"), m_settings.overlay.showProfileSelector);
        o.insert(QStringLiteral("show_screenshot"), m_settings.overlay.showScreenshot);
        o.insert(QStringLiteral("hide_from_capture"), m_settings.overlay.hideFromCapture);
        o.insert(QStringLiteral("hide_from_capture_supported"), overlayHideFromCaptureSupported());
        o.insert(QStringLiteral("screenshots_dir"), m_settings.screenshotsDir);
        o.insert(QStringLiteral("shortcuts_backend"), shortcutBackend());
        return o;
    };

    auto shortcutsJson = [this]() {
        QJsonArray list;
        for (const QString &id : GlobalShortcuts::ids()) {
            QString sequence;
            if (m_shortcuts && m_shortcuts->available())
                sequence = m_shortcuts->get(id);
            else if (id == QStringLiteral("toggle_overlay"))
                sequence = m_settings.overlay.toggleOverlay;
            else if (id == QStringLiteral("toggle_recording"))
                sequence = m_settings.overlay.toggleRecording;
            else if (id == QStringLiteral("toggle_streaming"))
                sequence = m_settings.overlay.toggleStreaming;
            else if (id == QStringLiteral("screenshot"))
                sequence = m_settings.overlay.screenshot;
            else if (id == QStringLiteral("toggle_replay"))
                sequence = m_settings.overlay.toggleReplay;
            QJsonObject entry;
            entry.insert(QStringLiteral("id"), id);
            entry.insert(QStringLiteral("label"), GlobalShortcuts::label(id));
            entry.insert(QStringLiteral("sequence"), sequence);
            entry.insert(QStringLiteral("default"), GlobalShortcuts::defaultFor(id));
            list.append(entry);
        }
        QJsonObject o;
        o.insert(QStringLiteral("backend"), shortcutBackend());
        o.insert(QStringLiteral("available"), m_shortcuts && m_shortcuts->available());
        o.insert(QStringLiteral("shortcuts"), list);
        return o;
    };

    if (method == QLatin1String("get_overlay_status"))
        return statusJson();
    if (method == QLatin1String("get_overlay_settings"))
        return settingsJson();
    if (method == QLatin1String("get_global_shortcuts"))
        return shortcutsJson();
    if (method == QLatin1String("list_displays"))
        return displaysJson();
    if (method == QLatin1String("get_overlay_display"))
        return overlayDisplayJson();
    if (method == QLatin1String("get_display_information"))
        return displayInformationJson(params.value(QStringLiteral("id")).toString());
    if (method == QLatin1String("get_display_status")) {
        QJsonObject o = overlayDisplayJson();
        o.insert(QStringLiteral("connected_count"), QGuiApplication::screens().size());
        QScreen *primary = primaryOverlayScreen();
        o.insert(QStringLiteral("primary_id"), primary ? stableDisplayId(primary) : QString());
        o.insert(QStringLiteral("overlay_screen"), m_shownScreenName);
        return o;
    }
    if (method == QLatin1String("refresh_displays")) {
        onDisplaysChanged();
        return displaysJson();
    }
    if (method == QLatin1String("set_overlay_display")) {
        const QString id = params.value(QStringLiteral("id")).toString().trimmed();
        if (id.isEmpty())
            return fail(QStringLiteral("A display id is required. Use list_displays to read the ids."));
        QString error;
        if (!selectOverlayDisplay(id, &error))
            return fail(error);
        QJsonObject result = overlayDisplayJson();
        const QString connector = result.value(QStringLiteral("selected")).toObject()
                                      .value(QStringLiteral("connector")).toString();
        const QString shownOn = m_shownScreenName;
        const bool applied = m_overlayVisible && shownOn == connector;
        result.insert(QStringLiteral("selection_saved"), true);
        result.insert(QStringLiteral("applied_to_overlay"), applied);
        result.insert(QStringLiteral("overlay_screen"), shownOn);
        if (m_overlayVisible && !applied)
            return fail(QStringLiteral("The selection was saved, but the overlay is still on %1.")
                            .arg(shownOn));
        return result;
    }
    if (method == QLatin1String("test_overlay_display")) {
        QString error;
        if (!openTestOverlay(params.value(QStringLiteral("id")).toString(), &error))
            return fail(error);
        QJsonObject result = overlayDisplayJson();
        result.insert(QStringLiteral("test_mode"), true);
        result.insert(QStringLiteral("overlay_screen"), m_shownScreenName);
        result.insert(QStringLiteral("recording"), isRecording());
        result.insert(QStringLiteral("streaming"), isStreaming());
        return result;
    }
    if (method == QLatin1String("get_overlay_monitor")) {
        QScreen *screen = findOverlayScreen(nullptr);
        const int index = screen ? QGuiApplication::screens().indexOf(screen) : -1;
        return QJsonObject{{QStringLiteral("index"), index},
                           {QStringLiteral("name"), screen ? screen->name() : m_settings.overlay.displayConnector},
                           {QStringLiteral("remember"), true},
                           {QStringLiteral("display_id"), m_settings.overlay.displayId},
                           {QStringLiteral("available"), screen != nullptr},
                           {QStringLiteral("labels"), QJsonArray::fromVariantList(overlayMonitorLabels())}};
    }

        if (method == QLatin1String("show_overlay") || method == QLatin1String("toggle_overlay")
        || method == QLatin1String("hide_overlay")) {
        if (!m_overlayWindow)
            return fail(QStringLiteral("The overlay window is not loaded. Start the Nebula desktop app."));
        if (method != QLatin1String("hide_overlay") && !m_settings.overlay.enabled)
            return fail(QStringLiteral("The overlay is disabled. Enable it in Overlay & Hotkeys first."));
        if (method == QLatin1String("hide_overlay")) {
            hideOverlay();
        } else if (method == QLatin1String("show_overlay")) {
            QString showError;
            if (!showOverlayInternal(false, {}, &showError))
                return fail(showError);
        } else if (m_overlayVisible) {
            hideOverlay();
        } else {
            QString showError;
            if (!showOverlayInternal(false, {}, &showError))
                return fail(showError);
        }
        return statusJson();
    }

    if (method == QLatin1String("set_global_shortcut")
        || method == QLatin1String("reset_global_shortcut")) {
        const QString id = params.value(QStringLiteral("id")).toString();
        if (id.isEmpty())
            return fail(QStringLiteral("A shortcut id is required."));
        const QString result = method == QLatin1String("reset_global_shortcut")
                                   ? resetOverlayShortcut(id)
                                   : setOverlayShortcut(id, params.value(QStringLiteral("sequence")).toString());
        if (!result.isEmpty())
            return fail(result);
        QJsonObject o = shortcutsJson();
        o.insert(QStringLiteral("settings"), settingsJson());
        return o;
    }

    if (method == QLatin1String("set_overlay_monitor")) {
        if (!params.contains(QStringLiteral("index")))
            return fail(QStringLiteral("An index is required. Use -1 for the primary display."));
        const int index = params.value(QStringLiteral("index")).toInt(-99);
        if (index < -1 || index >= QGuiApplication::screens().size())
            return fail(QStringLiteral("That monitor index is not available."));
        const QString id = index == -1 ? QStringLiteral("primary")
                                       : stableDisplayId(QGuiApplication::screens().at(index));
        QString error;
        if (!selectOverlayDisplay(id, &error))
            return fail(error);
        return statusJson();
    }

    if (method == QLatin1String("set_overlay_settings")) {
        QJsonObject shortcuts = params.value(QStringLiteral("shortcuts")).toObject();
        for (const char *key : {"toggle_overlay", "toggle_recording", "toggle_streaming", "screenshot", "toggle_replay"}) {
            if (params.contains(QLatin1String(key)))
                shortcuts.insert(QLatin1String(key), params.value(QLatin1String(key)));
        }
        if (shortcuts.contains(QStringLiteral("toggle_replay")))
            return fail(QStringLiteral("Instant replay is not implemented yet."));

        QHash<QString, QString> wanted{
            {QStringLiteral("toggle_overlay"), m_settings.overlay.toggleOverlay},
            {QStringLiteral("toggle_recording"), m_settings.overlay.toggleRecording},
            {QStringLiteral("toggle_streaming"), m_settings.overlay.toggleStreaming},
            {QStringLiteral("screenshot"), m_settings.overlay.screenshot},
            {QStringLiteral("toggle_replay"), m_settings.overlay.toggleReplay},
        };
        for (auto it = shortcuts.constBegin(); it != shortcuts.constEnd(); ++it) {
            if (wanted.contains(it.key()))
                wanted[it.key()] = it.value().toString();
        }

        // Validate every value before the first change, so a rejected request
        // leaves the whole overlay configuration as it was.
        if (!shortcuts.isEmpty()) {
            QString shortcutError;
            if (!m_shortcuts || !m_shortcuts->validate(wanted, &shortcutError))
                return fail(shortcutError.isEmpty()
                                ? QStringLiteral("Global shortcuts are not available on this desktop.")
                                : shortcutError);
        }
        if (params.value(QStringLiteral("hide_from_capture")).toBool()
            && !overlayHideFromCaptureSupported()
            && params.contains(QStringLiteral("hide_from_capture")))
            return fail(QStringLiteral("Hiding the overlay from capture needs KDE Plasma Wayland."));
        if (params.contains(QStringLiteral("monitor_index"))) {
            const int index = params.value(QStringLiteral("monitor_index")).toInt(-99);
            if (index < -1 || index >= QGuiApplication::screens().size())
                return fail(QStringLiteral("That monitor index is not available."));
        }

        for (auto it = shortcuts.constBegin(); it != shortcuts.constEnd(); ++it) {
            const QString e = setOverlayShortcut(it.key(), wanted.value(it.key()));
            if (!e.isEmpty())
                return fail(e);
        }
        if (params.contains(QStringLiteral("enabled")))
            setOverlayEnabled(params.value(QStringLiteral("enabled")).toBool());
        if (params.contains(QStringLiteral("remember_monitor")))
            setOverlayRememberMonitor(params.value(QStringLiteral("remember_monitor")).toBool());
        if (params.contains(QStringLiteral("dim_opacity")))
            setOverlayDimOpacity(params.value(QStringLiteral("dim_opacity")).toInt());
        if (params.contains(QStringLiteral("overlay_scale"))) {
            const int scale = params.value(QStringLiteral("overlay_scale")).toInt(-1);
            if (scale < 80 || scale > 125)
                return fail(QStringLiteral("overlay_scale must be between 80 and 125 percent."));
            setOverlayScale(scale);
        }
        for (const char *key : {"replay", "recording", "streaming", "vr", "performance",
                                "quick_actions", "profile_selector", "screenshot"}) {
            const QString name = QStringLiteral("show_") + QString::fromLatin1(key);
            if (params.contains(name))
                setOverlayElementVisible(QString::fromLatin1(key), params.value(name).toBool(true));
        }
        if (params.contains(QStringLiteral("hide_from_capture")))
            setOverlayHideFromCapture(params.value(QStringLiteral("hide_from_capture")).toBool());
        if (params.contains(QStringLiteral("monitor_index")))
            setOverlayMonitor(params.value(QStringLiteral("monitor_index")).toInt(-99));
        return QJsonObject{{QStringLiteral("settings"), settingsJson()},
                           {QStringLiteral("status"), statusJson()}};
    }

    if (method == QLatin1String("start_recording")) {
        if (m_recorder && m_recorder->isRunning())
            return QJsonObject{{QStringLiteral("started"), true},
                               {QStringLiteral("already_recording"), true},
                               {QStringLiteral("recording"), true}};
        startRecording();
        QJsonObject o{{QStringLiteral("started"), isRecording()},
                      {QStringLiteral("recording"), isRecording()},
                      {QStringLiteral("pending"), m_pendingRecord},
                      {QStringLiteral("paused"), recordingPaused()},
                      {QStringLiteral("time"), m_recordingTime},
                      {QStringLiteral("bitrate"), m_recordingBitrate}};
        if (!m_recordingError.isEmpty()) {
            o.insert(QStringLiteral("error"), m_recordingError);
            o.insert(QStringLiteral("error_kind"), m_recordingErrorKind);
        }
        return o;
    }
    if (method == QLatin1String("stop_recording")) {
        const bool active = m_recorder || m_pendingRecord;
        if (!active)
            return QJsonObject{{QStringLiteral("stopped"), true},
                               {QStringLiteral("already_stopped"), true}};
        stopRecording();
        return QJsonObject{{QStringLiteral("stopped"), true},
                           {QStringLiteral("recording"), isRecording()},
                           {QStringLiteral("streaming"), isStreaming()},
                           {QStringLiteral("stream_state"), m_streamState}};
    }
    if (method == QLatin1String("toggle_recording")) {
        toggleRecording();
        return QJsonObject{{QStringLiteral("recording"), isRecording()},
                           {QStringLiteral("streaming"), isStreaming()},
                           {QStringLiteral("pending"), m_pendingRecord},
                           {QStringLiteral("error"), m_recordingError}};
    }
    if (method == QLatin1String("get_recording_status")) {
        QJsonObject o{{QStringLiteral("recording"), isRecording()},
                      {QStringLiteral("active"), isRecording()},
                      {QStringLiteral("paused"), recordingPaused()},
                      {QStringLiteral("time"), m_recordingTime},
                      {QStringLiteral("bitrate"), m_recordingBitrate},
                      {QStringLiteral("fps"), m_recordingFps.toDouble()},
                      {QStringLiteral("size"), m_recordingSize},
                      {QStringLiteral("size_bytes"), double(recordingSizeBytes())},
                      {QStringLiteral("resolution"), recordingResolution()},
                      {QStringLiteral("encoder"), m_recordingEncoder},
                      {QStringLiteral("dropped_frames"), m_recordingDropped},
                      {QStringLiteral("error"), m_recordingError},
                      {QStringLiteral("error_kind"), m_recordingErrorKind},
                      {QStringLiteral("streaming"), isStreaming()}};
        return o;
    }
    if (method == QLatin1String("start_recording_and_streaming")) {
        const QVariantMap result = startRecordingAndStreaming();
        QJsonObject o = QJsonObject::fromVariantMap(result);
        o.insert(QStringLiteral("recording_active"), isRecording());
        o.insert(QStringLiteral("streaming_active"), isStreaming());
        o.insert(QStringLiteral("stream_state"), m_streamState);
        return o;
    }
    if (method == QLatin1String("start_streaming")) {
        if (m_streamer && m_streamer->isRunning())
            return QJsonObject{{QStringLiteral("started"), true},
                               {QStringLiteral("already_live"), true},
                               {QStringLiteral("state"), m_streamState}};
        startStreaming();
        QJsonObject o{{QStringLiteral("started"), isStreaming()},
                      {QStringLiteral("state"), m_streamState},
                      {QStringLiteral("live"), isStreaming()},
                      {QStringLiteral("reconnecting"), m_streamReconnecting},
                      {QStringLiteral("destination"), streamDestinationName()}};
        if (!m_streamError.isEmpty())
            o.insert(QStringLiteral("error"), m_streamError);
        return o;
    }
    if (method == QLatin1String("stop_streaming")) {
        const bool active = m_streamer || m_streamReconnecting || m_pendingStream;
        if (!active)
            return QJsonObject{{QStringLiteral("stopped"), true}, {QStringLiteral("already_stopped"), true},
                               {QStringLiteral("state"), m_streamState}};
        stopStreaming();
        return QJsonObject{{QStringLiteral("stopped"), true}, {QStringLiteral("live"), isStreaming()},
                           {QStringLiteral("state"), m_streamState}};
    }
    if (method == QLatin1String("toggle_streaming")) {
        toggleStreaming();
        QJsonObject o{{QStringLiteral("streaming"), isStreaming()},
                      {QStringLiteral("state"), m_streamState},
                      {QStringLiteral("reconnecting"), m_streamReconnecting}};
        if (!m_streamError.isEmpty())
            o.insert(QStringLiteral("error"), m_streamError);
        return o;
    }
    if (method == QLatin1String("get_streaming_status")) {
        QJsonObject o{{QStringLiteral("live"), isStreaming()},
                      {QStringLiteral("state"), m_streamState},
                      {QStringLiteral("reconnecting"), m_streamReconnecting},
                      {QStringLiteral("reconnect_attempt"), m_streamReconnectAttempt},
                      {QStringLiteral("reconnect_max"), m_settings.stream.reconnectMaxAttempts},
                      {QStringLiteral("destination"), streamDestinationName()},
                      {QStringLiteral("destination_id"), m_settings.stream.activeDestinationId},
                      {QStringLiteral("time"), m_streamTime},
                      {QStringLiteral("bitrate"), m_streamBitrate},
                      {QStringLiteral("current_kbps"), m_streamCurrentKbps},
                      {QStringLiteral("target_kbps"), m_streamTargetKbps},
                      {QStringLiteral("upload_kbps"), m_streamUploadKbps},
                      {QStringLiteral("stability"), m_streamStability},
                      {QStringLiteral("network_dropped_frames"), m_streamNetworkDropped},
                      {QStringLiteral("encoder_dropped_frames"), m_streamEncoderDropped},
                      {QStringLiteral("capture_dropped_frames"), m_streamCaptureDropped},
                      {QStringLiteral("encoder_lag_frames"), m_streamEncoderLag},
                      {QStringLiteral("audio_active"), m_streamAudioActive},
                      {QStringLiteral("error"), m_streamError},
                      {QStringLiteral("error_kind"), m_streamErrorKind}};
        return o;
    }

    return fail(QStringLiteral("Unknown overlay method: %1").arg(method));
}

void AppController::startOverlayIpc()
{
    if (m_overlayIpc)
        return;
    m_overlayIpc = new OverlayIpcServer(this, this);
    QString error;
    if (!m_overlayIpc->start(&error))
        logWarn(QStringLiteral("overlay"), error);
}

void AppController::setOverlayWindow(OverlayWindow *window)
{
    m_overlayWindow = window;
    if (m_overlayWindow) {
        connect(m_overlayWindow, &OverlayWindow::shownChanged, this, [this](bool shown) {
            if (m_overlayVisible != shown) {
                m_overlayVisible = shown;
                emit overlayChanged();
            }
        });
    }
    if (KWinCaptureRule::supported()) {
        QString error;
        if (!KWinCaptureRule::setEnabled(m_settings.overlay.hideFromCapture, &error))
            logWarn(QStringLiteral("overlay"), error);
    }
    emit overlayChanged();
}

bool AppController::showOverlayInternal(bool test, const QString &testDisplayId, QString *outError)
{
    auto failShow = [this, outError](const QString &message) {
        if (outError)
            *outError = message;
        showMessage(message, QStringLiteral("error"));
        return false;
    };
    if (!test && !m_settings.overlay.enabled)
        return failShow(QStringLiteral("The overlay is disabled in Settings."));
    if (!m_overlayWindow)
        return failShow(QStringLiteral("The overlay is only available in the desktop app."));
    m_overlayTestMode = test;
    m_testDisplayId = test ? testDisplayId : QString();
    m_overlayWindow->setTestMode(test);
    QString error;
    QScreen *target = overlayTargetScreen(&error);
    if (!target) {
        m_overlayTestMode = false;
        m_testDisplayId.clear();
        m_overlayWindow->setTestMode(false);
        emit overlayChanged();
        return failShow(error.isEmpty() ? QStringLiteral("The selected display is not available.") : error);
    }
    // A mapped layer-shell surface is not moved reliably by setScreen().
    // Recreate it when a second show request targets another display, for
    // example when Test Overlay is pressed for a different monitor while the
    // overlay is already open.
    if (m_overlayWindow->isShown() && m_shownScreenName != target->name()) {
        m_overlayWindow->hideNow();
        m_overlayVisible = false;
        m_shownScreenName.clear();
    }
    if (!m_overlayWindow->showOverlay(&error)) {
        m_overlayTestMode = false;
        m_testDisplayId.clear();
        m_overlayWindow->setTestMode(false);
        emit overlayChanged();
        return failShow(error.isEmpty() ? QStringLiteral("The selected display is not available.") : error);
    }
    if (outError)
        outError->clear();
    m_overlayVisible = true;
    m_shownScreenName = m_overlayWindow->screenName();
    m_lastDisplayWarning.clear();
    if (m_settings.overlay.hideFromCapture)
        QTimer::singleShot(250, this, []() { KWinCaptureRule::refresh(true); });
    emit overlayChanged();
    return true;
}

void AppController::showOverlay()
{
    showOverlayInternal(false);
}

void AppController::testOverlayDisplay()
{
    QString error;
    if (!openTestOverlay({}, &error))
        showMessage(error, QStringLiteral("error"));
}

bool AppController::openTestOverlay(const QString &id, QString *error)
{
    QString reason;
    if (!id.isEmpty()) {
        if (!findScreenForId(id, &reason)) {
            if (error)
                *error = reason;
            return false;
        }
    } else if (!overlayTargetScreen(&reason)) {
        if (error)
            *error = reason;
        return false;
    }
    if (!showOverlayInternal(true, id, error)) {
        if (error && error->isEmpty())
            *error = QStringLiteral("The test overlay could not open.");
        return false;
    }
    showMessage(QStringLiteral("Test overlay: no recording or streaming. Press Escape to close."),
                QStringLiteral("info"));
    return true;
}

void AppController::hideOverlay()
{
    if (m_overlayWindow) {
        m_overlayWindow->hideOverlay();
        m_overlayWindow->setTestMode(false);
    }
    m_overlayTestMode = false;
    m_testDisplayId.clear();
    m_shownScreenName.clear();
    if (m_overlayVisible) {
        m_overlayVisible = false;
        emit overlayChanged();
    }
}

void AppController::toggleOverlay()
{
    if (m_overlayVisible)
        hideOverlay();
    else
        showOverlay();
}

void AppController::setOverlayEnabled(bool enabled)
{
    if (m_settings.overlay.enabled == enabled)
        return;
    m_settings.overlay.enabled = enabled;
    if (!enabled)
        hideOverlay();
    markDirty();
    saveNow();
    emit overlayChanged();
}

QString AppController::setOverlayShortcut(const QString &id, const QString &sequence)
{
    if (!GlobalShortcuts::ids().contains(id))
        return QStringLiteral("Unknown shortcut id: %1").arg(id);
    if (id == QStringLiteral("toggle_replay"))
        return QStringLiteral("Instant replay is not implemented yet.");
    if (!m_shortcuts || !m_shortcuts->available()) {
        return QStringLiteral("Global shortcuts are not available on this desktop. %1")
            .arg(m_shortcuts ? m_shortcuts->backend() : QString());
    }
    const QString conflict = m_shortcuts->conflictFor(sequence, id);
    if (!conflict.isEmpty())
        return QStringLiteral("Shortcut conflict with %1.").arg(conflict);
    QString error;
    if (!m_shortcuts->set(id, sequence, &error))
        return error;

    if (id == QStringLiteral("toggle_overlay"))
        m_settings.overlay.toggleOverlay = sequence;
    else if (id == QStringLiteral("toggle_recording"))
        m_settings.overlay.toggleRecording = sequence;
    else if (id == QStringLiteral("toggle_streaming"))
        m_settings.overlay.toggleStreaming = sequence;
    else if (id == QStringLiteral("screenshot"))
        m_settings.overlay.screenshot = sequence;
    markDirty();
    saveNow();
    emit overlayChanged();
    return {};
}

QString AppController::resetOverlayShortcut(const QString &id)
{
    if (!GlobalShortcuts::ids().contains(id))
        return QStringLiteral("Unknown shortcut id: %1").arg(id);
    if (id == QStringLiteral("toggle_replay"))
        return QStringLiteral("Instant replay is not implemented yet.");
    return setOverlayShortcut(id, GlobalShortcuts::defaultFor(id));
}

QString AppController::shortcutConflict(const QString &sequence, const QString &ignoreId) const
{
    return m_shortcuts ? m_shortcuts->conflictFor(sequence, ignoreId) : QString();
}

QString AppController::keySequence(int key, int modifiers) const
{
    if (key <= 0 || key == Qt::Key_Control || key == Qt::Key_Shift || key == Qt::Key_Alt
        || key == Qt::Key_Meta || key == Qt::Key_AltGr)
        return {};
    return QKeySequence(key | modifiers).toString(QKeySequence::PortableText);
}

void AppController::setOverlayMonitor(int index)
{
    if (index == -1) {
        setOverlayDisplay(QStringLiteral("primary"));
        return;
    }
    const int count = QGuiApplication::screens().size();
    if (index < -1 || index >= count) {
        showMessage(QStringLiteral("That monitor is not available."), QStringLiteral("error"));
        return;
    }
    setOverlayDisplay(stableDisplayId(QGuiApplication::screens().at(index)));
}

void AppController::setOverlayDisplay(const QString &id)
{
    QString error;
    if (!selectOverlayDisplay(id, &error))
        showMessage(error, QStringLiteral("error"));
}

bool AppController::selectOverlayDisplay(const QString &id, QString *error)
{
    QString reason;
    QScreen *screen = findScreenForId(id, &reason);
    if (!screen) {
        if (error)
            *error = reason;
        return false;
    }
    OverlaySettings &o = m_settings.overlay;
    const bool primaryChoice = id == QLatin1String("primary");
    o.displayId = primaryChoice ? QStringLiteral("primary") : stableDisplayId(screen);
    o.displayConnector = screen->name();
    o.displayManufacturer = screen->manufacturer();
    o.displayModel = screen->model();
    o.displaySerial = screen->serialNumber();
    o.monitorIndex = QGuiApplication::screens().indexOf(screen);
    o.monitorName = screen->name();
    o.rememberMonitor = true;
    m_testDisplayId.clear();
    markDirty();
    saveNow();
    if (m_overlayVisible && m_overlayWindow) {
        // Recreate the layer-shell surface so the compositor really places it
        // on the new output. setScreen() on a mapped surface is not guaranteed
        // to move it on every KWin version.
        const bool test = m_overlayTestMode;
        m_overlayWindow->hideNow();
        m_overlayVisible = false;
        m_shownScreenName.clear();
        if (!showOverlayInternal(test, {}) && error)
            *error = QStringLiteral("The selection was saved, but the overlay could not open on it.");
    }
    emit displaysChanged();
    emit overlayChanged();
    return true;
}

void AppController::refreshDisplays()
{
    onDisplaysChanged();
}

QJsonObject AppController::displaysJson() const
{
    QJsonArray displays;
    int index = 0;
    for (QScreen *screen : QGuiApplication::screens())
        displays.append(displayObject(screen, index++));
    QScreen *primary = primaryOverlayScreen();
    QString reason;
    const bool available = findOverlayScreen(&reason) != nullptr;
    return QJsonObject{{QStringLiteral("displays"), displays},
                       {QStringLiteral("count"), displays.size()},
                       {QStringLiteral("selected_id"), m_settings.overlay.displayId},
                       {QStringLiteral("selected_available"), available},
                       {QStringLiteral("selected_reason"), available ? QString() : reason},
                       {QStringLiteral("primary_id"), primary ? stableDisplayId(primary) : QString()}};
}

QJsonObject AppController::overlayDisplayJson() const
{
    QString reason;
    QScreen *screen = findOverlayScreen(&reason);
    QJsonObject selected;
    if (screen) {
        selected = displayObject(screen, QGuiApplication::screens().indexOf(screen));
        selected.insert(QStringLiteral("available"), true);
    } else {
        selected = QJsonObject{{QStringLiteral("id"), m_settings.overlay.displayId},
                               {QStringLiteral("connector"), m_settings.overlay.displayConnector},
                               {QStringLiteral("manufacturer"), m_settings.overlay.displayManufacturer},
                               {QStringLiteral("model"), m_settings.overlay.displayModel},
                               {QStringLiteral("serial"), m_settings.overlay.displaySerial},
                               {QStringLiteral("connected"), false},
                               {QStringLiteral("available"), false}};
    }
    return QJsonObject{{QStringLiteral("selected_id"), m_settings.overlay.displayId},
                       {QStringLiteral("available"), screen != nullptr},
                       {QStringLiteral("reason"), screen ? QString() : reason},
                       {QStringLiteral("selected"), selected},
                       {QStringLiteral("displays"), QJsonArray::fromVariantList(overlayDisplays())},
                       {QStringLiteral("overlay_visible"), m_overlayVisible},
                       {QStringLiteral("test_mode"), m_overlayTestMode}};
}

QJsonObject AppController::displayInformationJson(const QString &id) const
{
    if (id.isEmpty())
        return displaysJson();
    QString reason;
    QScreen *screen = findScreenForId(id, &reason);
    if (!screen)
        return QJsonObject{{QStringLiteral("id"), id},
                           {QStringLiteral("connected"), false},
                           {QStringLiteral("available"), false},
                           {QStringLiteral("reason"), reason}};
    QJsonObject o = displayObject(screen, QGuiApplication::screens().indexOf(screen));
    o.insert(QStringLiteral("available"), true);
    return o;
}

void AppController::setOverlayRememberMonitor(bool remember)
{
    if (m_settings.overlay.rememberMonitor == remember)
        return;
    m_settings.overlay.rememberMonitor = remember;
    markDirty();
    saveNow();
    if (m_overlayWindow)
        m_overlayWindow->refreshScreen();
    emit overlayChanged();
}

void AppController::setOverlayHideFromCapture(bool enabled)
{
    if (enabled && !KWinCaptureRule::supported()) {
        showMessage(QStringLiteral("Hiding the overlay from capture needs KDE Plasma Wayland."),
                    QStringLiteral("error"));
        return;
    }
    QString error;
    if (!KWinCaptureRule::setEnabled(enabled, &error)) {
        showMessage(error, QStringLiteral("error"));
        return;
    }
    m_settings.overlay.hideFromCapture = enabled;
    markDirty();
    saveNow();
    emit overlayChanged();
}

void AppController::setOverlayDimOpacity(int opacity)
{
    opacity = std::clamp(opacity, 20, 100);
    if (m_settings.overlay.dimOpacity == opacity)
        return;
    m_settings.overlay.dimOpacity = opacity;
    markDirty();
    emit overlayChanged();
}

void AppController::raiseMainWindow()
{
    for (QWindow *window : QGuiApplication::topLevelWindows()) {
        if (!window || !window->isVisible())
            continue;
        if (m_overlayWindow && window == m_overlayWindow->window())
            continue;
        if (window->type() == Qt::Tool)
            continue;
        window->show();
        window->raise();
        window->requestActivate();
    }
}

void AppController::takeScreenshot()
{
    m_screenshotAttempts = 0;
    if (!m_capture.running()) {
        m_pendingScreenshot = true;
        if (!ensureCapture()) {
            m_pendingScreenshot = false;
            return;
        }
        showMessage(QStringLiteral("Starting capture for a screenshot…"), QStringLiteral("info"));
        return;
    }
    saveScreenshotNow();
}

void AppController::saveScreenshotNow()
{
    const FramePtr frame = m_capture.latestFrame();
    if (!frame) {
        if (m_pendingScreenshot && ++m_screenshotAttempts < 20) {
            QTimer::singleShot(300, this, [this]() {
                if (m_pendingScreenshot)
                    saveScreenshotNow();
            });
            return;
        }
        m_pendingScreenshot = false;
        m_screenshotAttempts = 0;
        showMessage(QStringLiteral("No capture frame is ready for a screenshot."),
                    QStringLiteral("error"));
        return;
    }
    m_pendingScreenshot = false;
    m_screenshotAttempts = 0;
    QImage image = frameToImage(*frame);
    if (image.isNull()) {
        showMessage(QStringLiteral("The screenshot frame could not be read."), QStringLiteral("error"));
        return;
    }
    const QString dir = m_settings.screenshotsDir.isEmpty()
                            ? defaultScreenshotsDir()
                            : m_settings.screenshotsDir;
    if (!ensureDir(dir)) {
        showMessage(QStringLiteral("Cannot create %1.").arg(dir),
                    QStringLiteral("error"));
        return;
    }
    const QString name = QStringLiteral("Nebula_%1.png")
                             .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd_HH-mm-ss")));
    const QString path = QDir(dir).absoluteFilePath(name);
    if (!image.save(path, "PNG")) {
        showMessage(QStringLiteral("The screenshot could not be saved."), QStringLiteral("error"));
        return;
    }
    showMessage(QStringLiteral("Screenshot saved to %1").arg(path), QStringLiteral("success"));
}

QString AppController::overlayBackend() const
{
    return m_overlayWindow ? m_overlayWindow->backend() : QStringLiteral("Unavailable");
}

QString AppController::overlayStatusText() const
{
    QString monitor = QStringLiteral("unavailable");
    if (QScreen *screen = overlayTargetScreen(nullptr)) {
        monitor = screen->name();
    } else if (m_settings.overlay.displayId == QLatin1String("primary")) {
        monitor = QStringLiteral("primary display unavailable");
    } else if (!m_settings.overlay.displayConnector.isEmpty()) {
        monitor = QStringLiteral("%1 (unavailable)").arg(m_settings.overlay.displayConnector);
    }
    QString text = QStringLiteral("Overlay: %1 · monitor %2 · shortcuts: %3")
                       .arg(overlayBackend(), monitor, shortcutBackend());
    if (overlayHideFromCaptureSupported())
        text += m_settings.overlay.hideFromCapture ? QStringLiteral(" · hidden from capture")
                                                   : QStringLiteral(" · visible to capture");
    if (!m_overlayWindow)
        text = QStringLiteral("Overlay window is not loaded. Start the desktop app.");
    return text;
}

QVariantList AppController::overlayMonitorLabels() const
{
    QVariantList list;
    for (const QString &label : overlayDisplayLabels())
        list << label;
    return list;
}

QString AppController::stableDisplayId(const QScreen *screen) const
{
    if (!screen)
        return {};
    const QString manufacturer = screen->manufacturer().trimmed();
    const QString model = screen->model().trimmed();
    const QString serial = screen->serialNumber().trimmed();
    const QString connector = screen->name().trimmed();
    if (!serial.isEmpty())
        return QStringLiteral("edid:%1|%2|%3").arg(manufacturer, model, serial);
    if (!manufacturer.isEmpty() || !model.isEmpty())
        return QStringLiteral("model:%1|%2|%3").arg(manufacturer, model, connector);
    if (!connector.isEmpty())
        return QStringLiteral("connector:%1").arg(connector);
    return QStringLiteral("unknown:display");
}

QString AppController::displayLabel(const QScreen *screen, int index) const
{
    if (!screen)
        return QStringLiteral("Unknown display");
    QString model = screen->model();
    // KWin sometimes prefixes the model with the connector, for example
    // "HDMI-A-1-Sceptre J20". Keep the raw value in the JSON, but not in the label.
    if (!screen->name().isEmpty() && model.startsWith(screen->name() + QLatin1Char('-')))
        model = model.mid(screen->name().size() + 1);
    QString maker = QStringLiteral("%1 %2").arg(screen->manufacturer(), model).simplified();
    if (maker.isEmpty())
        maker = screen->name();
    else if (!screen->name().isEmpty() && screen->name() != maker)
        maker += QStringLiteral(" (%1)").arg(screen->name());
    if (maker.isEmpty())
        maker = QStringLiteral("Unknown display");
    QString label = QStringLiteral("Monitor %1 — %2 — %3×%4 @ %5 Hz")
                        .arg(index + 1)
                        .arg(maker)
                        .arg(screen->geometry().width())
                        .arg(screen->geometry().height())
                        .arg(qRound(screen->refreshRate()));
    if (isPrimaryDisplay(screen))
        label += QStringLiteral(" (Primary)");
    return label;
}

void AppController::refreshPrimaryDisplay()
{
    // Qt's primaryScreen() on Wayland is the first screen, not necessarily KDE's
    // primary output. Ask KScreen for the real priority, and fall back to Qt when
    // the KDE tool is not installed.
    const QString tool = QStandardPaths::findExecutable(QStringLiteral("kscreen-doctor"));
    if (!tool.isEmpty()) {
        QProcess process;
        process.start(tool, {QStringLiteral("-j")});
        if (process.waitForFinished(1500)) {
            const QJsonObject root = QJsonDocument::fromJson(process.readAllStandardOutput()).object();
            for (const QJsonValue &value : root.value(QStringLiteral("outputs")).toArray()) {
                const QJsonObject output = value.toObject();
                if (output.value(QStringLiteral("enabled")).toBool()
                    && output.value(QStringLiteral("priority")).toInt(-1) == 1) {
                    const QString name = output.value(QStringLiteral("name")).toString();
                    if (!name.isEmpty()) {
                        m_primaryConnector = name;
                        return;
                    }
                }
            }
        }
    }
    QScreen *primary = QGuiApplication::primaryScreen();
    m_primaryConnector = primary ? primary->name() : QString();
}

bool AppController::isPrimaryDisplay(const QScreen *screen) const
{
    if (!screen)
        return false;
    if (!m_primaryConnector.isEmpty())
        return screen->name() == m_primaryConnector;
    return screen == QGuiApplication::primaryScreen();
}

QScreen *AppController::primaryOverlayScreen() const
{
    for (QScreen *screen : QGuiApplication::screens()) {
        if (isPrimaryDisplay(screen))
            return screen;
    }
    return QGuiApplication::primaryScreen();
}

QJsonObject AppController::displayObject(const QScreen *screen, int index) const
{
    QJsonObject o;
    if (!screen)
        return o;
    const QRect g = screen->geometry();
    const QRect a = screen->availableGeometry();
    o.insert(QStringLiteral("id"), stableDisplayId(screen));
    o.insert(QStringLiteral("connector"), screen->name());
    o.insert(QStringLiteral("name"), screen->name());
    o.insert(QStringLiteral("manufacturer"), screen->manufacturer());
    o.insert(QStringLiteral("model"), screen->model());
    o.insert(QStringLiteral("serial"), screen->serialNumber());
    o.insert(QStringLiteral("label"), displayLabel(screen, index));
    o.insert(QStringLiteral("short_label"), QStringLiteral("Monitor %1").arg(index + 1));
    o.insert(QStringLiteral("resolution"), QStringLiteral("%1×%2").arg(g.width()).arg(g.height()));
    o.insert(QStringLiteral("width"), g.width());
    o.insert(QStringLiteral("height"), g.height());
    o.insert(QStringLiteral("refresh_hz"), screen->refreshRate());
    o.insert(QStringLiteral("refresh_text"), QStringLiteral("%1 Hz").arg(qRound(screen->refreshRate())));
    o.insert(QStringLiteral("position"), QStringLiteral("%1, %2").arg(g.x()).arg(g.y()));
    o.insert(QStringLiteral("x"), g.x());
    o.insert(QStringLiteral("y"), g.y());
    o.insert(QStringLiteral("available_geometry"),
             QJsonObject{{QStringLiteral("x"), a.x()}, {QStringLiteral("y"), a.y()},
                         {QStringLiteral("width"), a.width()}, {QStringLiteral("height"), a.height()}});
    o.insert(QStringLiteral("scale"), screen->devicePixelRatio());
    o.insert(QStringLiteral("orientation"),
             screen->orientation() == Qt::PortraitOrientation
                     || screen->orientation() == Qt::InvertedPortraitOrientation
                 ? QStringLiteral("portrait")
                 : QStringLiteral("landscape"));
    o.insert(QStringLiteral("primary"), isPrimaryDisplay(screen));
    o.insert(QStringLiteral("connected"), true);
    o.insert(QStringLiteral("selected"), findOverlayScreen(nullptr) == screen);
    o.insert(QStringLiteral("index"), index);
    return o;
}

QVariantList AppController::overlayDisplays() const
{
    QVariantList list;
    int index = 0;
    for (QScreen *screen : QGuiApplication::screens())
        list << displayObject(screen, index++).toVariantMap();
    return list;
}

QStringList AppController::overlayDisplayLabels() const
{
    QStringList list{QStringLiteral("Primary Display")};
    int index = 0;
    for (QScreen *screen : QGuiApplication::screens())
        list << displayLabel(screen, index++);
    return list;
}

QStringList AppController::overlayDisplayIds() const
{
    QStringList list{QStringLiteral("primary")};
    for (QScreen *screen : QGuiApplication::screens())
        list << stableDisplayId(screen);
    return list;
}

QScreen *AppController::findScreenForId(const QString &id, QString *reason) const
{
    if (id == QLatin1String("primary")) {
        QScreen *primary = primaryOverlayScreen();
        if (!primary && reason)
            *reason = QStringLiteral("The primary display is not available.");
        return primary;
    }
    for (QScreen *screen : QGuiApplication::screens()) {
        if (stableDisplayId(screen) == id)
            return screen;
    }
    for (QScreen *screen : QGuiApplication::screens()) {
        if (screen->name() == id)
            return screen;
    }
    if (id.startsWith(QLatin1String("connector:"))) {
        const QString connector = id.mid(QStringLiteral("connector:").size());
        for (QScreen *screen : QGuiApplication::screens()) {
            if (screen->name() == connector)
                return screen;
        }
    }
    if (reason)
        *reason = QStringLiteral("No connected display matches %1.").arg(id);
    return nullptr;
}

QScreen *AppController::findOverlayScreen(QString *reason) const
{
    const OverlaySettings &o = m_settings.overlay;
    const QList<QScreen *> screens = QGuiApplication::screens();
    if (o.displayId == QLatin1String("primary")
        || (o.displayId.isEmpty() && o.displayConnector.isEmpty() && o.monitorIndex < 0)) {
        QScreen *primary = primaryOverlayScreen();
        if (!primary && reason)
            *reason = QStringLiteral("The primary display is not available.");
        return primary;
    }
    if (!o.displayId.isEmpty()) {
        for (QScreen *screen : screens) {
            if (stableDisplayId(screen) == o.displayId)
                return screen;
        }
    }
    if (!o.displayConnector.isEmpty()) {
        for (QScreen *screen : screens) {
            if (screen->name() != o.displayConnector)
                continue;
            // A connector alone is not proof of identity when the saved record
            // has EDID fields. Reject a different monitor attached to the same
            // connector instead of silently adopting it and overwriting the id.
            const bool serialOk = o.displaySerial.isEmpty()
                                  || screen->serialNumber().trimmed() == o.displaySerial;
            const bool modelOk = o.displayModel.isEmpty()
                                 || screen->model().trimmed() == o.displayModel;
            const bool makerOk = o.displayManufacturer.isEmpty()
                                 || screen->manufacturer().trimmed() == o.displayManufacturer;
            if (serialOk && modelOk && makerOk)
                return screen;
        }
    }
    if (!o.displaySerial.isEmpty()) {
        QList<QScreen *> matches;
        for (QScreen *screen : screens) {
            if (screen->serialNumber().trimmed() == o.displaySerial)
                matches << screen;
        }
        if (matches.size() == 1)
            return matches.first();
    }
    if (!o.displayModel.isEmpty() || !o.displayManufacturer.isEmpty()) {
        QList<QScreen *> matches;
        for (QScreen *screen : screens) {
            const bool modelOk = o.displayModel.isEmpty() || screen->model().trimmed() == o.displayModel;
            const bool makerOk = o.displayManufacturer.isEmpty()
                                 || screen->manufacturer().trimmed() == o.displayManufacturer;
            if (modelOk && makerOk)
                matches << screen;
        }
        if (matches.size() == 1)
            return matches.first();
    }
    if (o.displayId.isEmpty() && o.monitorIndex >= 0 && o.monitorIndex < screens.size())
        return screens.at(o.monitorIndex);
    if (reason) {
        const QString saved = !o.displayConnector.isEmpty() ? o.displayConnector
                             : !o.displayModel.isEmpty() ? o.displayModel
                                                         : o.displayId;
        *reason = QStringLiteral("The selected display (%1) is not connected. Connect it again or choose another display.")
                      .arg(saved);
    }
    return nullptr;
}

QScreen *AppController::overlayTargetScreen(QString *reason) const
{
    if (!m_testDisplayId.isEmpty()) {
        QScreen *screen = findScreenForId(m_testDisplayId, reason);
        if (screen)
            return screen;
        return nullptr;
    }
    return findOverlayScreen(reason);
}

bool AppController::overlayDisplayAvailable() const
{
    return findOverlayScreen(nullptr) != nullptr;
}

QString AppController::overlayDisplayStatusText() const
{
    QString reason;
    QScreen *screen = findOverlayScreen(&reason);
    if (!screen) {
        if (m_settings.overlay.displayId == QLatin1String("primary"))
            return QStringLiteral("The primary display is not available.");
        return reason.isEmpty() ? QStringLiteral("The selected display is not available.")
                                : reason;
    }
    int index = QGuiApplication::screens().indexOf(screen);
    const QRect a = screen->availableGeometry();
    QString text = displayLabel(screen, index);
    text += QStringLiteral(" · %1×%2 at scale %3 · position %4,%5")
                .arg(a.width())
                .arg(a.height())
                .arg(screen->devicePixelRatio(), 0, 'f', 2)
                .arg(a.x())
                .arg(a.y());
    return text;
}

void AppController::migrateOverlayDisplay()
{
    if (m_overlayMigrated)
        return;
    m_overlayMigrated = true;
    OverlaySettings &o = m_settings.overlay;
    if (!o.displayId.isEmpty())
        return;
    if (!o.displayConnector.isEmpty()) {
        for (QScreen *screen : QGuiApplication::screens()) {
            if (screen->name() == o.displayConnector) {
                o.displayId = stableDisplayId(screen);
                o.displayManufacturer = screen->manufacturer();
                o.displayModel = screen->model();
                o.displaySerial = screen->serialNumber();
                o.monitorIndex = QGuiApplication::screens().indexOf(screen);
                o.monitorName = screen->name();
                markDirty();
                saveNow();
                return;
            }
        }
        // The display is not connected right now. Keep the connector selection
        // so it can resolve when the display returns.
        o.displayId = QStringLiteral("connector:%1").arg(o.displayConnector);
        markDirty();
        saveNow();
        return;
    }
    if (o.monitorIndex >= 0 && o.monitorIndex < QGuiApplication::screens().size()) {
        QScreen *screen = QGuiApplication::screens().at(o.monitorIndex);
        o.displayId = stableDisplayId(screen);
        o.displayConnector = screen->name();
        o.displayManufacturer = screen->manufacturer();
        o.displayModel = screen->model();
        o.displaySerial = screen->serialNumber();
        o.monitorName = screen->name();
        markDirty();
        saveNow();
        return;
    }
    o.displayId = QStringLiteral("primary");
    o.monitorIndex = -1;
    o.monitorName.clear();
    markDirty();
    saveNow();
}

void AppController::connectDisplaySignals(QScreen *screen)
{
    if (!screen)
        return;
    connect(screen, &QScreen::geometryChanged, this, &AppController::onDisplaysChanged,
            Qt::UniqueConnection);
    connect(screen, &QScreen::availableGeometryChanged, this, &AppController::onDisplaysChanged,
            Qt::UniqueConnection);
    connect(screen, &QScreen::orientationChanged, this, &AppController::onDisplaysChanged,
            Qt::UniqueConnection);
    connect(screen, &QScreen::physicalSizeChanged, this, &AppController::onDisplaysChanged,
            Qt::UniqueConnection);
    connect(screen, &QScreen::virtualGeometryChanged, this, &AppController::onDisplaysChanged,
            Qt::UniqueConnection);
}

void AppController::onDisplaysChanged()
{
    m_displaySignature = screenSignature();
    refreshPrimaryDisplay();
    if (!m_overlayMigrated)
        migrateOverlayDisplay();
    if (!m_settings.overlay.displayId.isEmpty()
        && m_settings.overlay.displayId != QLatin1String("primary")) {
        QString reason;
        QScreen *screen = findOverlayScreen(&reason);
        if (screen) {
            OverlaySettings &o = m_settings.overlay;
            const QString stable = stableDisplayId(screen);
            if (o.displayId != stable || o.displayConnector != screen->name()
                || o.displayManufacturer != screen->manufacturer()
                || o.displayModel != screen->model() || o.displaySerial != screen->serialNumber()
                || o.monitorIndex != QGuiApplication::screens().indexOf(screen)
                || o.monitorName != screen->name()) {
                o.displayId = stable;
                o.displayConnector = screen->name();
                o.displayManufacturer = screen->manufacturer();
                o.displayModel = screen->model();
                o.displaySerial = screen->serialNumber();
                o.monitorIndex = QGuiApplication::screens().indexOf(screen);
                o.monitorName = screen->name();
                markDirty();
                saveNow();
            }
        }
    }
    const bool available = overlayDisplayAvailable();
    if (!available) {
        QString reason;
        findOverlayScreen(&reason);
        if (reason != m_lastDisplayWarning) {
            m_lastDisplayWarning = reason;
            showMessage(reason, QStringLiteral("error"));
        }
        if (m_overlayVisible)
            hideOverlay();
    } else {
        m_lastDisplayWarning.clear();
        if (m_overlayVisible && m_overlayWindow) {
            QString reason;
            QScreen *target = overlayTargetScreen(&reason);
            if (!target) {
                hideOverlay();
                showMessage(reason, QStringLiteral("error"));
            } else if (m_shownScreenName != target->name()) {
                const bool test = m_overlayTestMode;
                const QString testId = m_testDisplayId;
                m_overlayWindow->hideNow();
                m_overlayVisible = false;
                m_shownScreenName.clear();
                showOverlayInternal(test, testId);
            } else {
                m_overlayWindow->refreshScreen();
            }
        }
    }
    emit displaysChanged();
    emit overlayChanged();
}

bool AppController::overlayHideFromCaptureSupported() const
{
    return KWinCaptureRule::supported();
}

void AppController::refreshRecordings()
{
    m_recordings->refresh(m_settings.recordingsDir);
    refreshRecovery();
}

void AppController::removeRecording(int row)
{
    const QString path = m_recordings->pathAt(row);
    if (path.isEmpty()) {
        showMessage(QStringLiteral("The recording is not in the list."), QStringLiteral("error"));
        return;
    }
    removeRecordingPath(path);
}

void AppController::removeRecordingPath(const QString &path)
{
    QString error;
    if (deleteRecordingFile(path, &error))
        showMessage(QStringLiteral("Recording deleted"), QStringLiteral("info"));
    else
        showMessage(error, QStringLiteral("error"));
}

void AppController::openRecording(int row)
{
    playRecording(row);
}

void AppController::playRecording(int row)
{
    playRecordingPath(m_recordings->pathAt(row));
}

void AppController::playRecordingPath(const QString &path)
{
    if (path.isEmpty())
        return;
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(path)))
        showMessage(QStringLiteral("No application can play this file."), QStringLiteral("error"));
}

void AppController::openRecordingLocation(int row)
{
    openRecordingLocationPath(m_recordings->pathAt(row));
}

void AppController::openRecordingLocationPath(const QString &path)
{
    if (path.isEmpty())
        return;
    QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).absolutePath()));
}

bool AppController::renameRecording(int row, const QString &newName)
{
    const QString path = m_recordings->pathAt(row);
    if (path.isEmpty()) {
        showMessage(QStringLiteral("The recording is not in the list."), QStringLiteral("error"));
        return false;
    }
    return renameRecordingPath(path, newName);
}

bool AppController::renameRecordingPath(const QString &path, const QString &newName)
{
    QString error;
    if (!renameRecordingFile(path, newName, &error)) {
        showMessage(error, QStringLiteral("error"));
        return false;
    }
    showMessage(QStringLiteral("Recording renamed."), QStringLiteral("success"));
    return true;
}

QVariantMap AppController::recordingDetailsForPath(const QString &path) const
{
    return recordingDetails(m_recordings->rowForPath(path));
}

QVariantMap AppController::recordingDetails(int row) const
{
    QVariantMap map = m_recordings->get(row);
    if (map.isEmpty())
        return map;
    const QString path = map.value(QStringLiteral("path")).toString();
    const MediaInfo info = probeMedia(path);
    map[QStringLiteral("valid")] = info.valid;
    map[QStringLiteral("bitrateKbps")] = double(info.bitrateKbps);
    map[QStringLiteral("audioCodec")] = info.audioCodec;
    map[QStringLiteral("location")] = QFileInfo(path).absolutePath();
    map[QStringLiteral("durationSeconds")] = double(info.durationMs) / 1000.0;
    map[QStringLiteral("sizeBytes")] = double(QFileInfo(path).size());
    return map;
}

void AppController::openRecordingsFolder()
{
    ensureDir(m_settings.recordingsDir);
    QDesktopServices::openUrl(QUrl::fromLocalFile(m_settings.recordingsDir));
}

void AppController::refreshRecovery()
{
    const int count = int(scanRecoverable(m_settings.recordingsDir).size());
    if (count != m_recoveryCount) {
        m_recoveryCount = count;
        emit recoveryChanged();
    }
}

void AppController::recoverAll()
{
    const auto items = scanRecoverable(m_settings.recordingsDir);
    if (items.isEmpty()) {
        showMessage(QStringLiteral("No interrupted recording to repair."), QStringLiteral("info"));
        return;
    }
    int ok = 0;
    QStringList failures;
    for (const RecoveryItem &item : items) {
        QString recovered;
        QString error;
        if (recoverItem(item, &recovered, &error))
            ++ok;
        else
            failures << QFileInfo(item.videoPath).fileName();
    }
    refreshRecovery();
    refreshRecordings();
    if (failures.isEmpty())
        showMessage(QStringLiteral("Recovered %1 recording(s).").arg(ok),
                    QStringLiteral("success"));
    else
        showMessage(QStringLiteral("Recovered %1, failed: %2").arg(ok).arg(failures.join(QStringLiteral(", "))),
                    QStringLiteral("error"));
}

void AppController::runDiagnostics()
{
    m_capsMap.insert(QStringLiteral("updated"),
                     QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss")));
    emit capsChanged();
    showMessage(QStringLiteral("Diagnostics refreshed"), QStringLiteral("success"));
}

} // namespace nb
