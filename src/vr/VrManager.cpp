// SPDX-License-Identifier: GPL-3.0-or-later
#include "vr/VrManager.h"

#include "core/Core.h"

#include <QCoreApplication>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusReply>
#include <QDBusServiceWatcher>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QSet>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>

#include <algorithm>

namespace nb {
namespace {

const QString kWivrnService = QStringLiteral("io.github.wivrn.Server");
const QString kWivrnPath = QStringLiteral("/io/github/wivrn/Server");
const QString kWivrnInterface = QStringLiteral("io.github.wivrn.Server");

QString cleanAppName(const QString &raw)
{
    QString name = QFileInfo(raw).completeBaseName();
    if (name.isEmpty())
        name = raw;
    name.replace(QLatin1Char('_'), QLatin1Char(' '));
    name = name.trimmed();
    if (name.size() > 1)
        name[0] = name.at(0).toUpper();
    return name;
}

QString runtimeManifestDir(const QString &path)
{
    return QFileInfo(path).absolutePath();
}

QString resolveLibraryPath(const QString &manifestPath, const QString &libraryPath)
{
    if (libraryPath.isEmpty())
        return {};
    QString p = libraryPath;
    p.replace(QStringLiteral("$ORIGIN"), runtimeManifestDir(manifestPath));
    if (QDir::isAbsolutePath(p))
        return QDir::cleanPath(p);
    return QDir(runtimeManifestDir(manifestPath)).absoluteFilePath(p);
}

VrRuntimeInfo parseRuntimeManifest(const QString &path, const QString &source)
{
    VrRuntimeInfo info;
    info.filePath = QDir::cleanPath(path);
    info.source = source;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        info.name = QFileInfo(path).fileName();
        return info;
    }
    const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
    const QJsonObject runtime = root.value(QStringLiteral("runtime")).toObject();
    if (runtime.isEmpty())
        return info;
    info.name = runtime.value(QStringLiteral("name")).toString();
    if (info.name.isEmpty())
        info.name = runtime.value(QStringLiteral("library_path")).toString();
    const QString lib = runtime.value(QStringLiteral("library_path")).toString();
    info.libraryPath = resolveLibraryPath(path, lib);
    info.version = root.value(QStringLiteral("file_format_version")).toString();
    info.available = !info.libraryPath.isEmpty() && QFileInfo::exists(info.libraryPath);
    return info;
}

bool containsAny(const QString &haystack, const QStringList &needles)
{
    for (const QString &n : needles) {
        if (haystack.contains(n, Qt::CaseInsensitive))
            return true;
    }
    return false;
}

QStringList readCmdline(const QString &procDir)
{
    QFile f(procDir + QStringLiteral("/cmdline"));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    const QByteArray data = f.read(8192);
    QStringList args;
    for (const QByteArray &part : data.split('\0')) {
        if (part.isEmpty())
            continue;
        args.append(QString::fromUtf8(part));
    }
    return args;
}

QString gameNameForProcess(const QString &exe, const QStringList &cmdline, const QString &comm)
{
    if (!exe.isEmpty() && !exe.contains(QStringLiteral("wine-preloader"), Qt::CaseInsensitive)
        && !exe.contains(QStringLiteral("wine64-preloader"), Qt::CaseInsensitive))
        return cleanAppName(exe);
    for (const QString &arg : cmdline) {
        if (arg.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive)
            && !arg.startsWith(QLatin1Char('-')) && !arg.startsWith(QStringLiteral("Z:"))) {
            return cleanAppName(arg.mid(arg.lastIndexOf(QLatin1Char('/')) + 1));
        }
    }
    return cleanAppName(comm);
}

bool isRuntimeProcess(const QString &comm, const QString &exe)
{
    static const QStringList skipComm{
        QStringLiteral("wivrn-server"), QStringLiteral("wivrn-dashboard"),
        QStringLiteral("wivrnctl"), QStringLiteral("monado"), QStringLiteral("monado-service"),
        QStringLiteral("vrcompositor"), QStringLiteral("vrmonitor"),
        QStringLiteral("vrserver"), QStringLiteral("vrwebhelper"),
        QStringLiteral("steam"), QStringLiteral("steamwebhelper"),
        QStringLiteral("xrizer"), QStringLiteral("nebula"),
        QStringLiteral("sddm"), QStringLiteral("kwin_wayland"), QStringLiteral("pipewire"),
        QStringLiteral("wine-preloader"), QStringLiteral("wineserver")};
    for (const QString &s : skipComm) {
        if (comm.compare(s, Qt::CaseInsensitive) == 0)
            return true;
    }
    if (exe.contains(QStringLiteral("/steamapps/common/SteamVR/"), Qt::CaseInsensitive)
        || exe.contains(QStringLiteral("/wivrn/"), Qt::CaseInsensitive)
        || exe.contains(QStringLiteral("/monado/"), Qt::CaseInsensitive))
        return true;
    return false;
}

QString logWivrnPath()
{
    const QString state = QStandardPaths::writableLocation(QStandardPaths::GenericStateLocation);
    const QString root = state + QStringLiteral("/wivrn");
    if (!QFileInfo::exists(root))
        return {};
    QString best;
    QDateTime bestTime;
    QDirIterator it(root, {QStringLiteral("server_logs_*.txt")}, QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        const QFileInfo fi(path);
        if (!bestTime.isValid() || fi.lastModified() > bestTime) {
            bestTime = fi.lastModified();
            best = path;
        }
    }
    return best;
}

bool wivrnSignalConnected()
{
    return QDBusConnection::sessionBus().isConnected();
}

} // namespace

VrManager::VrManager(QObject *parent)
    : QObject(parent)
    , m_probe(new VrWindowProbe(this))
{
    m_status.eyeBufferNote =
        QStringLiteral("Direct OpenXR eye-buffer capture is unsupported on WiVRn/Monado with "
                       "documented external APIs. Nebula records the game's desktop mirror or "
                       "the display instead. See the OpenXR diagnostics for the investigation.");
    m_status.eyeBufferInvestigation =
        QStringLiteral("Checked the OpenXR loader and WiVRn 26.11 interfaces: the runtime does "
                       "not expose game eye buffers to another process. The WiVRn D-Bus service "
                       "reports headset/session state only, and the optional debug-gui readback "
                       "needs a compile-time build feature and is debug-only. A Vulkan layer that "
                       "hooks xrEndFrame was not injected because it can interfere with rendering "
                       "and must be validated per runtime. Stereo/eye outputs therefore remain "
                       "unavailable.");

    connect(m_probe, &VrWindowProbe::windowsUpdated, this, [this]() {
        refresh();
        emit windowsChanged();
    });

    auto requestRefresh = [this]() {
        QTimer::singleShot(0, this, [this]() { refresh(); });
    };
    if (wivrnSignalConnected()) {
        QDBusConnection::sessionBus().connect(
            kWivrnService, kWivrnPath, QStringLiteral("org.freedesktop.DBus.Properties"),
            QStringLiteral("PropertiesChanged"), this,
            SLOT(onWivrnPropertiesChanged(QDBusMessage)));
        QDBusConnection::sessionBus().connect(
            kWivrnService, kWivrnPath, kWivrnInterface, QStringLiteral("ServerError"), this,
            SLOT(onWivrnServerError(QDBusMessage)));
        auto *watcher = new QDBusServiceWatcher(
            kWivrnService, QDBusConnection::sessionBus(),
            QDBusServiceWatcher::WatchForRegistration | QDBusServiceWatcher::WatchForUnregistration,
            this);
        connect(watcher, &QDBusServiceWatcher::serviceRegistered, this, requestRefresh);
        connect(watcher, &QDBusServiceWatcher::serviceUnregistered, this, requestRefresh);
    }

    auto *timer = new QTimer(this);
    timer->setInterval(2500);
    connect(timer, &QTimer::timeout, this, [this]() { refresh(); });
    timer->start();
    refresh();
}

VrManager::~VrManager()
{
    if (m_probe)
        m_probe->cleanup();
}

void VrManager::onWivrnPropertiesChanged(QDBusMessage)
{
    QTimer::singleShot(0, this, [this]() { refresh(); });
}

void VrManager::onWivrnServerError(QDBusMessage message)
{
    if (message.arguments().size() >= 2)
        m_status.wivrnInfo.error = message.arguments().at(1).toString();
    QTimer::singleShot(0, this, [this]() { refresh(); });
}

QString VrManager::statusText() const
{
    const VrWivrnInfo &w = m_status.wivrnInfo;
    QStringList parts;
    if (!m_status.runtimeName.isEmpty() && m_status.activeRuntime.isEmpty() == false)
        parts << m_status.runtimeName;
    if (!m_status.app.name.isEmpty())
        parts << m_status.app.name;
    if (m_status.wivrn && w.serverRunning) {
        if (w.sessionRunning)
            return parts.isEmpty() ? QStringLiteral("WiVRn session running")
                                   : QStringLiteral("WiVRn session running — %1").arg(parts.join(QStringLiteral(" · ")));
        if (w.headsetConnected)
            return QStringLiteral("WiVRn headset connected");
        return m_status.apps.isEmpty() ? QStringLiteral("WiVRn server ready — headset not connected")
                                       : QStringLiteral("WiVRn server ready — %1").arg(m_status.app.name);
    }
    if (m_status.wivrn && w.installed)
        return QStringLiteral("WiVRn installed — server stopped");
    if (m_status.monado && m_status.runtimeRunning)
        return QStringLiteral("Monado running");
    if (m_status.steamvr && m_status.runtimeRunning)
        return QStringLiteral("SteamVR running");
    if (!m_status.apps.isEmpty())
        return QStringLiteral("VR application running — %1").arg(m_status.app.name);
    if (!m_status.runtimeName.isEmpty())
        return QStringLiteral("OpenXR runtime configured — %1").arg(m_status.runtimeName);
    return QStringLiteral("No VR runtime detected");
}

bool VrManager::windowsProbeSupported() const
{
    return m_probe && VrWindowProbe::supported();
}

QString VrManager::windowsProbeError() const
{
    return m_probe ? m_probe->lastError() : QString();
}

SourceSettings VrManager::suggestedMirror() const
{
    SourceSettings s;
    s.kind = CaptureKind::VrMirror;
    const VrWindowInfo w = primaryMirrorWindow();
    if (!w.id.isEmpty() || !w.caption.isEmpty()) {
        s.label = w.caption.isEmpty() ? QStringLiteral("VR mirror window") : w.caption;
    } else {
        s.label = m_status.wivrn ? QStringLiteral("VR mirror (WiVRn)")
                                 : QStringLiteral("VR mirror window");
    }
    return s;
}

VrWindowInfo VrManager::primaryMirrorWindow() const
{
    const QString appName = m_status.app.name;
    for (const VrWindowInfo &w : m_status.windows) {
        if (!w.mirrorCandidate)
            continue;
        if (!appName.isEmpty() && w.appName.compare(appName, Qt::CaseInsensitive) == 0)
            return w;
    }
    for (const VrWindowInfo &w : m_status.windows) {
        if (w.mirrorCandidate)
            return w;
    }
    for (const VrWindowInfo &w : m_status.windows) {
        if (w.vrCandidate)
            return w;
    }
    return {};
}

void VrManager::detectOpenXr(VrStatus &next)
{
    // The OpenXR loader order: XR_RUNTIME_JSON, user config, system config,
    // then the data directories. Nebula only reads these files and never writes
    // active_runtime.json or replaces the runtime.
    QString activePath;
    QString activeSource;
    const QString envPath = qEnvironmentVariable("XR_RUNTIME_JSON");
    if (!envPath.isEmpty()) {
        activePath = envPath;
        activeSource = QStringLiteral("XR_RUNTIME_JSON");
    }
    const QString configHome = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation);
    if (activePath.isEmpty()) {
        const QString user = configHome + QStringLiteral("/openxr/1/active_runtime.json");
        if (QFileInfo::exists(user)) {
            activePath = user;
            activeSource = QStringLiteral("user config");
        }
    }
    if (activePath.isEmpty()) {
        const QStringList configDirs = qEnvironmentVariable("XDG_CONFIG_DIRS")
                                           .split(QLatin1Char(':'), Qt::SkipEmptyParts);
        for (const QString &dir : configDirs) {
            const QString p = dir + QStringLiteral("/openxr/1/active_runtime.json");
            if (QFileInfo::exists(p)) {
                activePath = p;
                activeSource = QStringLiteral("system config");
                break;
            }
        }
    }
    if (activePath.isEmpty()) {
        const QString dataHome = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
        QStringList dataDirs{qEnvironmentVariable("XDG_DATA_DIRS")};
        dataDirs = dataDirs.join(QLatin1Char(':')).split(QLatin1Char(':'), Qt::SkipEmptyParts);
        if (dataDirs.isEmpty())
            dataDirs = {QStringLiteral("/usr/local/share"), QStringLiteral("/usr/share")};
        dataDirs.prepend(dataHome);
        for (const QString &dir : dataDirs) {
            const QString p = dir + QStringLiteral("/openxr/1/active_runtime.json");
            if (QFileInfo::exists(p)) {
                activePath = p;
                activeSource = QStringLiteral("system data");
                break;
            }
        }
    }

    QVector<VrRuntimeInfo> all;
    QSet<QString> seenFiles;
    QSet<QString> seenLibraries;
    auto libraryKey = [](const QString &path) {
        if (path.isEmpty())
            return QString();
        const QString canonical = QFileInfo(path).canonicalFilePath();
        return canonical.isEmpty() ? QDir::cleanPath(path) : canonical;
    };
    const QString activeLibraryKey = libraryKey(next.runtimeLibrary);
    if (!activePath.isEmpty()) {
        const VrRuntimeInfo active = parseRuntimeManifest(activePath, activeSource);
        if (!active.name.isEmpty() || !active.filePath.isEmpty()) {
            next.activeRuntime = active.filePath;
            next.runtimeName = active.name;
            next.runtimeLibrary = active.libraryPath;
            next.runtimeSource = activeSource;
            // If the selected runtime manifest is missing or invalid, still
            // report the path so diagnostics show what the loader would use.
            VrRuntimeInfo recorded = active;
            recorded.active = true;
            all.append(recorded);
            seenFiles.insert(recorded.filePath);
            if (!recorded.libraryPath.isEmpty())
                seenLibraries.insert(libraryKey(recorded.libraryPath));
            if (!recorded.available && !recorded.libraryPath.isEmpty())
                next.errors.append(QStringLiteral("The active OpenXR runtime library is missing: %1")
                                       .arg(recorded.libraryPath));
        }
    }

    QStringList manifestDirs;
    manifestDirs << configHome + QStringLiteral("/openxr/1");
    manifestDirs << QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
                        + QStringLiteral("/openxr/1");
    const QStringList cfgDirs = qEnvironmentVariable("XDG_CONFIG_DIRS")
                                    .split(QLatin1Char(':'), Qt::SkipEmptyParts);
    for (const QString &d : cfgDirs)
        manifestDirs << d + QStringLiteral("/openxr/1");
    QStringList dataDirs = qEnvironmentVariable("XDG_DATA_DIRS")
                               .split(QLatin1Char(':'), Qt::SkipEmptyParts);
    if (dataDirs.isEmpty())
        dataDirs = {QStringLiteral("/usr/local/share"), QStringLiteral("/usr/share")};
    for (const QString &d : dataDirs)
        manifestDirs << d + QStringLiteral("/openxr/1");
    manifestDirs.removeDuplicates();

    for (const QString &dirPath : manifestDirs) {
        QDir dir(dirPath);
        if (!dir.exists())
            continue;
        const QStringList files = dir.entryList({QStringLiteral("*.json")}, QDir::Files, QDir::Name);
        for (const QString &file : files) {
            if (file.startsWith(QStringLiteral("active_runtime"), Qt::CaseInsensitive))
                continue;
            const QString path = QDir::cleanPath(dir.absoluteFilePath(file));
            if (seenFiles.contains(path))
                continue;
            const VrRuntimeInfo info = parseRuntimeManifest(path, QStringLiteral("installed"));
            if (info.name.isEmpty() && info.libraryPath.isEmpty())
                continue;
            VrRuntimeInfo entry = info;
            // The same runtime can be installed system-wide while the active
            // manifest is a copy in the user config directory. Keep one row.
            const QString entryLibraryKey = libraryKey(entry.libraryPath);
            if (entry.filePath == next.activeRuntime
                || (next.activeRuntime.isEmpty() && !entryLibraryKey.isEmpty()
                    && entryLibraryKey == activeLibraryKey)
                || (!entryLibraryKey.isEmpty() && seenLibraries.contains(entryLibraryKey)))
                continue;
            if (!entryLibraryKey.isEmpty() && entryLibraryKey == activeLibraryKey)
                entry.active = true;
            all.append(entry);
            seenFiles.insert(path);
            if (!entryLibraryKey.isEmpty())
                seenLibraries.insert(entryLibraryKey);
        }
    }
    next.runtimes = all;

    // The loader library is separate from runtime manifests. Check the usual
    // library directories without invoking the loader itself (which could open
    // a VR session).
    const QStringList libDirs{
        QStringLiteral("/usr/lib"), QStringLiteral("/usr/lib64"),
        QStringLiteral("/usr/local/lib"), QStringLiteral("/usr/lib/x86_64-linux-gnu")};
    for (const QString &dir : libDirs) {
        const QDir d(dir);
        if (!d.exists())
            continue;
        if (!d.entryList({QStringLiteral("libopenxr_loader.so*")}, QDir::Files).isEmpty()) {
            next.openxrLoaderAvailable = true;
            break;
        }
    }
}

void VrManager::detectOpenVr(VrStatus &next)
{
    VrOpenVrInfo info;
    const QString configHome = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation);
    const QString path = configHome + QStringLiteral("/openvr/openvrpaths.vrpath");
    info.configPath = path;
    QFile f(path);
    if (f.open(QIODevice::ReadOnly)) {
        info.configFound = true;
        const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
        const QJsonArray runtime = o.value(QStringLiteral("runtime")).toArray();
        if (!runtime.isEmpty())
            info.runtimePath = runtime.at(0).toString();
    }
    if (info.runtimePath.isEmpty()) {
        // A few distributions install the compatibility layer without writing
        // openvrpaths.vrpath until SteamVR starts. Inspect the standard runtime
        // location only as a read-only detection hint.
        const QStringList hints{
            QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)
                + QStringLiteral("/xrizer"),
            QStringLiteral("/opt/xrizer"),
        };
        for (const QString &hint : hints) {
            const QString client = hint + QStringLiteral("/bin/linux64/vrclient.so");
            if (QFileInfo::exists(client)) {
                info.runtimePath = hint;
                break;
            }
        }
    }
    if (!info.runtimePath.isEmpty()) {
        info.vrclientPath = QDir(info.runtimePath).filePath(QStringLiteral("bin/linux64/vrclient.so"));
        info.runtimeAvailable = QFileInfo::exists(info.vrclientPath);
        const QString lower = (info.runtimePath + QLatin1Char(' ') + info.vrclientPath).toLower();
        info.xrizer = lower.contains(QStringLiteral("xrizer"));
        info.openComposite = lower.contains(QStringLiteral("opencomposite"));
        info.steamvr = lower.contains(QStringLiteral("steamvr"));
        if (!info.xrizer && !info.openComposite && !info.steamvr && info.runtimeAvailable) {
            // Report the compatibility layer by its folder name when it is a
            // custom install; never assume SteamVR.
            const QFileInfo target(info.vrclientPath);
            const QString canonical = target.canonicalFilePath().toLower();
            info.xrizer = canonical.contains(QStringLiteral("xrizer"));
            info.openComposite = canonical.contains(QStringLiteral("opencomposite"));
        }
    }
    next.openvr = info;
}

void VrManager::detectWivrn(VrStatus &next)
{
    VrWivrnInfo &w = next.wivrnInfo;
    const QString serverExe = QStandardPaths::findExecutable(QStringLiteral("wivrn-server"));
    const QString dashboardExe = QStandardPaths::findExecutable(QStringLiteral("wivrn-dashboard"));
    const bool serverProc = anyProcessRunning({QStringLiteral("wivrn-server"), QStringLiteral("wivrn_server")});
    const bool dashboardProc = anyProcessRunning({QStringLiteral("wivrn-dashboard")});
    bool serviceRegistered = false;
    if (QDBusConnection::sessionBus().isConnected()
        && QDBusConnection::sessionBus().interface()) {
        const QDBusReply<bool> registered =
            QDBusConnection::sessionBus().interface()->isServiceRegistered(kWivrnService);
        serviceRegistered = registered.isValid() && registered.value();
    }
    w.serviceRegistered = serviceRegistered;
    w.serverRunning = serverProc || serviceRegistered;
    w.dashboardRunning = dashboardProc;
    w.installed = !serverExe.isEmpty() || !dashboardExe.isEmpty() || serviceRegistered || serverProc;
    w.activeRuntimeNote.clear();

    if (w.installed && !m_wivrnVersionChecked) {
        m_wivrnVersionChecked = true;
        const QString exe = !serverExe.isEmpty() ? serverExe : dashboardExe;
        if (!exe.isEmpty()) {
            QProcess proc;
            proc.start(exe, {QStringLiteral("--version")});
            if (proc.waitForFinished(350)) {
                const QString out = QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
                const QString err = QString::fromUtf8(proc.readAllStandardError()).trimmed();
                m_wivrnVersion = !out.isEmpty() ? out : err;
            }
            if (m_wivrnVersion.isEmpty()) {
                proc.start(exe, {QStringLiteral("version")});
                if (proc.waitForFinished(300))
                    m_wivrnVersion = QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
            }
        }
    }
    {
        QString version = m_wivrnVersion.section(QLatin1Char('\n'), 0, 0).trimmed();
        static const QStringList prefixes{
            QStringLiteral("WiVRn version "), QStringLiteral("WiVRn "),
            QStringLiteral("wivrn-server "), QStringLiteral("wivrn-dashboard "),
            QStringLiteral("version ")};
        for (const QString &prefix : prefixes) {
            if (version.startsWith(prefix, Qt::CaseInsensitive)) {
                version = version.mid(prefix.size()).trimmed();
                break;
            }
        }
        m_wivrnVersion = version;
    }
    w.version = m_wivrnVersion;

    if (serviceRegistered) {
        QDBusMessage msg = QDBusMessage::createMethodCall(
            kWivrnService, kWivrnPath, QStringLiteral("org.freedesktop.DBus.Properties"),
            QStringLiteral("GetAll"));
        msg << kWivrnInterface;
        const QDBusMessage reply = QDBusConnection::sessionBus().call(msg, QDBus::Block, 400);
        if (reply.type() == QDBusMessage::ErrorMessage) {
            w.error = reply.errorMessage();
        } else if (!reply.arguments().isEmpty()) {
            QVariantMap props;
            const QVariant first = reply.arguments().at(0);
            if (first.userType() == qMetaTypeId<QDBusArgument>())
                props = qdbus_cast<QVariantMap>(first.value<QDBusArgument>());
            else
                props = first.toMap();
            auto readBool = [&props](const char *key, bool fallback) {
                const QVariant v = props.value(QString::fromLatin1(key));
                if (!v.isValid())
                    return fallback;
                if (v.userType() == qMetaTypeId<QDBusArgument>())
                    return qdbus_cast<bool>(v.value<QDBusArgument>());
                return v.toBool();
            };
            auto readString = [&props](const char *key, const QString &fallback = {}) {
                const QVariant v = props.value(QString::fromLatin1(key));
                if (!v.isValid())
                    return fallback;
                if (v.userType() == qMetaTypeId<QDBusArgument>())
                    return qdbus_cast<QString>(v.value<QDBusArgument>());
                return v.toString();
            };
            auto readUInt = [&props](const char *key) {
                const QVariant v = props.value(QString::fromLatin1(key));
                if (!v.isValid())
                    return 0u;
                if (v.userType() == qMetaTypeId<QDBusArgument>())
                    return qdbus_cast<uint>(v.value<QDBusArgument>());
                return v.toUInt();
            };
            auto readDouble = [&props](const char *key) {
                const QVariant v = props.value(QString::fromLatin1(key));
                if (!v.isValid())
                    return 0.0;
                if (v.userType() == qMetaTypeId<QDBusArgument>())
                    return qdbus_cast<double>(v.value<QDBusArgument>());
                return v.toDouble();
            };
            auto readStringList = [&props](const char *key) {
                const QVariant v = props.value(QString::fromLatin1(key));
                if (!v.isValid())
                    return QStringList{};
                if (v.userType() == qMetaTypeId<QDBusArgument>())
                    return qdbus_cast<QStringList>(v.value<QDBusArgument>());
                return v.toStringList();
            };
            auto readDoubleList = [&props](const char *key) {
                const QVariant v = props.value(QString::fromLatin1(key));
                if (!v.isValid())
                    return QVariantList{};
                if (v.userType() == qMetaTypeId<QDBusArgument>()) {
                    QVariantList out;
                    const QList<double> values = qdbus_cast<QList<double>>(v.value<QDBusArgument>());
                    for (double d : values)
                        out.append(d);
                    return out;
                }
                return v.toList();
            };
            w.headsetConnected = readBool("HeadsetConnected", false);
            w.sessionRunning = readBool("SessionRunning", false);
            w.systemName = readString("SystemName");
            w.preferredRefreshRate = readDouble("PreferredRefreshRate");
            w.availableRefreshRates = readDoubleList("AvailableRefreshRates");
            w.supportedCodecs = readStringList("SupportedCodecs");
            w.bitrateBps = int(readUInt("Bitrate"));
            w.pairingEnabled = readBool("PairingEnabled", false);
            w.encryptionEnabled = readBool("EncryptionEnabled", true);
            w.debugGui = readBool("debug-gui", false);
            const QString jsonConfig = readString("JsonConfiguration");
            if (!jsonConfig.isEmpty()) {
                const QJsonObject cfg = QJsonDocument::fromJson(jsonConfig.toUtf8()).object();
                w.encoder = cfg.value(QStringLiteral("encoder")).toString();
                w.debugGui = cfg.value(QStringLiteral("debug-gui")).toBool(w.debugGui);
                w.openvrCompatPath = cfg.value(QStringLiteral("openvr-compat-path")).toString();
                w.scale = cfg.value(QStringLiteral("scale")).toDouble(0.0);
                if (w.bitrateBps == 0)
                    w.bitrateBps = cfg.value(QStringLiteral("bitrate")).toInt(0);
            }
            // KnownKeys is a(ssx) and contains the pairing key. The key is
            // intentionally never read, stored or logged; the reported system
            // name is used for display and KnownKeys is never written.
        }
    }
    if (w.headsetName.isEmpty())
        w.headsetName = w.systemName;
    if (w.openvrCompatPath.isEmpty() && !next.openvr.runtimePath.isEmpty())
        w.openvrCompatPath = next.openvr.runtimePath;
    if (!w.openvrCompatPath.isEmpty()) {
        const QString lower = w.openvrCompatPath.toLower();
        w.openvrCompatKind = lower.contains(QStringLiteral("xrizer")) ? QStringLiteral("xrizer")
                            : lower.contains(QStringLiteral("opencomposite")) ? QStringLiteral("OpenComposite")
                            : lower.contains(QStringLiteral("steamvr")) ? QStringLiteral("SteamVR")
                            : QStringLiteral("OpenVR compatibility");
    }
    readWivrnLog(w);
    if (w.sessionRunning && !w.headsetConnected)
        w.activeRuntimeNote = QStringLiteral("Session reported running while the headset flag is false; treating the session as active.");
}

void VrManager::readWivrnLog(VrWivrnInfo &info)
{
    const QString path = logWivrnPath();
    if (path.isEmpty())
        return;
    info.logPath = path;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return;
    const qint64 size = f.size();
    f.seek(std::max<qint64>(0, size - 96 * 1024));
    const QStringList lines = QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'));
    QStringList summary;
    for (const QString &line : lines) {
        if (line.contains(QStringLiteral("ERROR"), Qt::CaseInsensitive)
            || line.contains(QStringLiteral("WARN"), Qt::CaseInsensitive)
            || line.contains(QStringLiteral("Client connected"), Qt::CaseInsensitive)
            || line.contains(QStringLiteral("Client "), Qt::CaseInsensitive)
            || line.contains(QStringLiteral("Request exit"), Qt::CaseInsensitive)
            || line.contains(QStringLiteral("No OpenXR client"), Qt::CaseInsensitive)
            || line.contains(QStringLiteral("Session state changed"), Qt::CaseInsensitive)) {
            const QString clean = line.trimmed();
            if (!clean.isEmpty() && !summary.contains(clean))
                summary.append(clean);
        }
    }
    while (summary.size() > 12)
        summary.removeFirst();
    info.logSummary = summary;
}

void VrManager::detectApps(VrStatus &next)
{
    QVector<VrAppInfo> apps;
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QDir proc(QStringLiteral("/proc"));
    const QStringList pids = proc.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &pidText : pids) {
        bool ok = false;
        const int pid = pidText.toInt(&ok);
        if (!ok || pid <= 0 || pid == QCoreApplication::applicationPid())
            continue;
        const QString dir = QStringLiteral("/proc/") + pidText;
        QFile commFile(dir + QStringLiteral("/comm"));
        if (!commFile.open(QIODevice::ReadOnly))
            continue;
        const QString comm = QString::fromUtf8(commFile.readAll()).trimmed();
        if (comm.isEmpty())
            continue;
        const QString exe = QFileInfo(dir + QStringLiteral("/exe")).symLinkTarget();
        if (isRuntimeProcess(comm, exe))
            continue;
        QFile mapsFile(dir + QStringLiteral("/maps"));
        if (!mapsFile.open(QIODevice::ReadOnly))
            continue;
        const QByteArray maps = mapsFile.readAll();
        if (maps.isEmpty())
            continue;
        const bool hasOpenXr = maps.contains("libopenxr_loader")
                               || maps.contains("openxr_wivrn")
                               || maps.contains("libopenxr_wivrn")
                               || maps.contains("libmonado_wivrn");
        const bool hasOpenVr = maps.contains("vrclient.so") || maps.contains("openvr_api")
                               || maps.contains("openvr_api.dll");
        const bool hasSteamVr = maps.contains("steamvr") || maps.contains("vrclient");
        if (!hasOpenXr && !hasOpenVr)
            continue;
        // Avoid treating compatibility-layer helper processes as games.
        const QString lowerExe = exe.toLower();
        if (lowerExe.endsWith(QStringLiteral("/xrizer")) || lowerExe.contains(QStringLiteral("wivrn"))
            || lowerExe.contains(QStringLiteral("monado")))
            continue;

        const QStringList cmdline = readCmdline(dir);
        VrAppInfo app;
        app.pid = pid;
        app.process = comm;
        app.exe = exe;
        app.name = gameNameForProcess(exe, cmdline, comm);
        if (app.name.isEmpty())
            continue;
        if (hasOpenVr || (hasSteamVr && !hasOpenXr)) {
            app.api = QStringLiteral("OpenVR");
            if (next.openvr.xrizer)
                app.runtime = QStringLiteral("OpenVR (xrizer)");
            else if (next.openvr.openComposite)
                app.runtime = QStringLiteral("OpenVR (OpenComposite)");
            else if (lowerExe.contains(QStringLiteral("steam")) || hasSteamVr)
                app.runtime = QStringLiteral("SteamVR");
            else
                app.runtime = QStringLiteral("OpenVR");
        } else {
            app.api = QStringLiteral("OpenXR");
            QString rt = next.runtimeName;
            if (rt.isEmpty() || rt == QStringLiteral("No active OpenXR runtime"))
                rt = QStringLiteral("OpenXR");
            if (maps.contains("openxr_wivrn") || maps.contains("libopenxr_wivrn"))
                rt = QStringLiteral("WiVRn");
            app.runtime = QStringLiteral("OpenXR (%1)").arg(rt);
        }
        for (const VrAppInfo &old : std::as_const(m_status.apps)) {
            if (old.pid == app.pid) {
                app.startedMs = old.startedMs > 0 ? old.startedMs : now;
                break;
            }
        }
        if (app.startedMs <= 0)
            app.startedMs = m_appStart.value(pid, now);
        apps.append(app);
    }
    std::sort(apps.begin(), apps.end(), [](const VrAppInfo &a, const VrAppInfo &b) {
        return QString::compare(a.name, b.name, Qt::CaseInsensitive) < 0;
    });
    // Prefer a game over a tool/launcher when several processes load OpenXR.
    static const QStringList launcherNames{
        QStringLiteral("xrizer"), QStringLiteral("wivrn"), QStringLiteral("monado"),
        QStringLiteral("steam"), QStringLiteral("opencomposite"), QStringLiteral("vrmonitor")};
    for (const VrAppInfo &a : apps) {
        if (!launcherNames.contains(a.process.toLower()) && a.name.compare(QStringLiteral("Nebula"), Qt::CaseInsensitive) != 0) {
            next.app = a;
            break;
        }
    }
    if (next.app.pid == 0 && !apps.isEmpty())
        next.app = apps.first();
    next.apps = apps;
}

void VrManager::classifyWindows(VrStatus &next)
{
    static const QStringList hints{
        QStringLiteral("vr"), QStringLiteral("wivrn"), QStringLiteral("monado"),
        QStringLiteral("steamvr"), QStringLiteral("openxr"), QStringLiteral("roblox"),
        QStringLiteral("beat saber"), QStringLiteral("vrchat"), QStringLiteral("blade"),
        QStringLiteral("bonelab"), QStringLiteral("gorilla"), QStringLiteral("superhot"),
        QStringLiteral("pavlov"), QStringLiteral("half-life"), QStringLiteral("skyrim"),
        QStringLiteral("fallout"), QStringLiteral("elite"), QStringLiteral("assetto"),
        QStringLiteral("dirt"), QStringLiteral("project cars"), QStringLiteral("iracing"),
        QStringLiteral("no man's sky"), QStringLiteral("subnautica"), QStringLiteral("into the radius"),
        QStringLiteral("walking dead"), QStringLiteral("contractors"), QStringLiteral("onward"),
        QStringLiteral("rec room"), QStringLiteral("ghost"), QStringLiteral("tetris"),
        QStringLiteral("lone echo"), QStringLiteral("stormland"), QStringLiteral("asgard"),
        QStringLiteral("moss"), QStringLiteral("keeper"), QStringLiteral("f1"),
        QStringLiteral("flight simulator"), QStringLiteral("x-plane")};
    for (VrWindowInfo &w : next.windows) {
        if (w.resourceClass.compare(QStringLiteral("nebula"), Qt::CaseInsensitive) == 0)
            continue;
        const QString haystack = w.caption + QLatin1Char(' ') + w.resourceClass;
        if (w.pid > 0) {
            for (const VrAppInfo &a : std::as_const(next.apps)) {
                if (a.pid == w.pid) {
                    w.vrCandidate = true;
                    w.appName = a.name;
                    break;
                }
            }
        }
        if (!w.vrCandidate) {
            for (const VrAppInfo &a : std::as_const(next.apps)) {
                if (haystack.contains(a.name, Qt::CaseInsensitive)
                    || haystack.contains(a.process, Qt::CaseInsensitive)) {
                    w.vrCandidate = true;
                    w.appName = a.name;
                    break;
                }
            }
        }
        if (!w.vrCandidate && containsAny(haystack, hints))
            w.vrCandidate = true;
        // A running VR app means its own normal window is the most likely
        // mirror, even if the title has no VR keyword.
        if (!w.vrCandidate && !next.apps.isEmpty() && w.pid == next.app.pid)
            w.vrCandidate = true;
        w.mirrorCandidate = w.vrCandidate && !w.minimized;
    }
}

void VrManager::loadTestState(VrStatus &next, bool *hasTestWindows)
{
    if (hasTestWindows)
        *hasTestWindows = false;
    const QString path = qEnvironmentVariable("NEBULA_TEST_VR_STATE_FILE");
    if (path.isEmpty())
        return;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        next.errors.append(QStringLiteral("Test VR state file could not be read: %1").arg(path));
        return;
    }
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        next.errors.append(QStringLiteral("Test VR state file is not valid JSON."));
        return;
    }
    const QJsonObject root = doc.object();
    next.simulated = true;

    const QJsonObject tw = root.value(QStringLiteral("wivrn")).toObject();
    if (!tw.isEmpty()) {
        VrWivrnInfo &w = next.wivrnInfo;
        w.installed = tw.value(QStringLiteral("installed")).toBool(true);
        w.serverRunning = tw.value(QStringLiteral("server_running")).toBool(false);
        w.serviceRegistered = tw.value(QStringLiteral("server_running")).toBool(false);
        w.dashboardRunning = tw.value(QStringLiteral("dashboard_running")).toBool(w.serverRunning);
        w.headsetConnected = tw.value(QStringLiteral("headset_connected")).toBool(false);
        w.sessionRunning = tw.value(QStringLiteral("session_running")).toBool(false);
        w.systemName = tw.value(QStringLiteral("system_name")).toString(QStringLiteral("Meta Quest 3S"));
        w.headsetName = tw.value(QStringLiteral("headset_name")).toString(w.systemName);
        w.version = tw.value(QStringLiteral("version")).toString(QStringLiteral("test simulation"));
        w.bitrateBps = tw.value(QStringLiteral("bitrate")).toInt(50000000);
        w.preferredRefreshRate = tw.value(QStringLiteral("refresh_rate")).toDouble(90.0);
        w.availableRefreshRates = tw.value(QStringLiteral("available_refresh_rates")).toVariant().toList();
        if (w.availableRefreshRates.isEmpty())
            w.availableRefreshRates = QVariantList{72, 80, 90, 120};
        w.supportedCodecs = tw.value(QStringLiteral("supported_codecs")).toString().isEmpty()
                                ? QStringList{QStringLiteral("h265")}
                                : QStringList{tw.value(QStringLiteral("supported_codecs")).toString()};
        w.encoder = tw.value(QStringLiteral("encoder")).toString(QStringLiteral("nvenc"));
        w.openvrCompatPath = tw.value(QStringLiteral("openvr_compat_path")).toString();
        w.openvrCompatKind = tw.value(QStringLiteral("openvr_compat_kind")).toString();
        w.error = tw.value(QStringLiteral("error")).toString(w.error);
    }
    if (root.contains(QStringLiteral("apps"))) {
        next.apps.clear();
        next.app = {};
        for (const QJsonValue &v : root.value(QStringLiteral("apps")).toArray()) {
            const QJsonObject o = v.toObject();
            VrAppInfo a;
            a.name = o.value(QStringLiteral("name")).toString();
            a.process = o.value(QStringLiteral("process")).toString(a.name);
            a.exe = o.value(QStringLiteral("exe")).toString();
            a.api = o.value(QStringLiteral("api")).toString(QStringLiteral("OpenXR"));
            a.runtime = o.value(QStringLiteral("runtime")).toString();
            a.pid = o.value(QStringLiteral("pid")).toInt();
            if (a.name.isEmpty())
                continue;
            for (const VrAppInfo &old : std::as_const(m_status.apps)) {
                if ((a.pid > 0 && old.pid == a.pid)
                    || (a.pid == 0 && old.name.compare(a.name, Qt::CaseInsensitive) == 0)) {
                    a.startedMs = old.startedMs;
                    break;
                }
            }
            if (a.startedMs <= 0)
                a.startedMs = QDateTime::currentMSecsSinceEpoch();
            next.apps.append(a);
        }
        if (!next.apps.isEmpty())
            next.app = next.apps.first();
    }
    if (root.contains(QStringLiteral("windows"))) {
        next.windows.clear();
        for (const QJsonValue &v : root.value(QStringLiteral("windows")).toArray()) {
            const QJsonObject o = v.toObject();
            VrWindowInfo w;
            w.id = o.value(QStringLiteral("id")).toString();
            w.caption = o.value(QStringLiteral("caption")).toString();
            w.resourceClass = o.value(QStringLiteral("resource_class")).toString();
            w.pid = o.value(QStringLiteral("pid")).toInt();
            w.x = o.value(QStringLiteral("x")).toInt();
            w.y = o.value(QStringLiteral("y")).toInt();
            w.width = o.value(QStringLiteral("width")).toInt();
            w.height = o.value(QStringLiteral("height")).toInt();
            w.minimized = o.value(QStringLiteral("minimized")).toBool();
            w.keepAbove = o.value(QStringLiteral("keep_above")).toBool();
            w.skipTaskbar = o.value(QStringLiteral("skip_taskbar")).toBool();
            if (w.id.isEmpty() && w.caption.isEmpty())
                continue;
            next.windows.append(w);
        }
        if (hasTestWindows)
            *hasTestWindows = true;
    } else if (root.contains(QStringLiteral("windows"))) {
        next.windows.clear();
    } else {
        next.windows.clear();
    }
    if (root.contains(QStringLiteral("openvr"))) {
        const QJsonObject ov = root.value(QStringLiteral("openvr")).toObject();
        next.openvr.configFound = ov.value(QStringLiteral("config_found")).toBool(next.openvr.configFound);
        next.openvr.runtimeAvailable = ov.value(QStringLiteral("available")).toBool(next.openvr.runtimeAvailable);
        next.openvr.xrizer = ov.value(QStringLiteral("xrizer")).toBool(next.openvr.xrizer);
        next.openvr.openComposite = ov.value(QStringLiteral("opencomposite")).toBool(next.openvr.openComposite);
        next.openvr.steamvr = ov.value(QStringLiteral("steamvr")).toBool(next.openvr.steamvr);
        next.openvr.runtimePath = ov.value(QStringLiteral("runtime_path")).toString(next.openvr.runtimePath);
        next.openvr.configPath = ov.value(QStringLiteral("config_path")).toString(next.openvr.configPath);
        next.openvr.vrclientPath = ov.value(QStringLiteral("vrclient_path")).toString(next.openvr.vrclientPath);
    }
    if (root.contains(QStringLiteral("openxr"))) {
        const QJsonObject ox = root.value(QStringLiteral("openxr")).toObject();
        if (ox.contains(QStringLiteral("name")))
            next.runtimeName = ox.value(QStringLiteral("name")).toString();
        if (ox.contains(QStringLiteral("active_runtime")))
            next.activeRuntime = ox.value(QStringLiteral("active_runtime")).toString();
        if (ox.contains(QStringLiteral("library_path")))
            next.runtimeLibrary = ox.value(QStringLiteral("library_path")).toString();
        if (ox.contains(QStringLiteral("source")))
            next.runtimeSource = ox.value(QStringLiteral("source")).toString();
        if (ox.contains(QStringLiteral("loader_available")))
            next.openxrLoaderAvailable = ox.value(QStringLiteral("loader_available")).toBool();
        next.runtimes.clear();
        for (const QJsonValue &rv : ox.value(QStringLiteral("runtimes")).toArray()) {
            const QJsonObject ro = rv.toObject();
            VrRuntimeInfo r;
            r.name = ro.value(QStringLiteral("name")).toString();
            r.libraryPath = ro.value(QStringLiteral("library_path")).toString();
            r.filePath = ro.value(QStringLiteral("file_path")).toString();
            r.source = ro.value(QStringLiteral("source")).toString();
            r.version = ro.value(QStringLiteral("version")).toString();
            r.available = ro.value(QStringLiteral("available")).toBool(!r.name.isEmpty());
            r.active = ro.value(QStringLiteral("active")).toBool(false);
            if (!r.name.isEmpty())
                next.runtimes.append(r);
        }
        if (next.runtimes.isEmpty() && (!next.runtimeName.isEmpty() || !next.activeRuntime.isEmpty())) {
            VrRuntimeInfo r;
            r.name = next.runtimeName.isEmpty() ? QStringLiteral("OpenXR") : next.runtimeName;
            r.libraryPath = next.runtimeLibrary;
            r.filePath = next.activeRuntime;
            r.source = next.runtimeSource;
            r.available = true;
            r.active = true;
            next.runtimes.append(r);
        }
    }
    if (root.contains(QStringLiteral("app_fps"))) {
        next.appFpsAvailable = true;
        next.appFps = root.value(QStringLiteral("app_fps")).toDouble();
    }
    if (root.contains(QStringLiteral("processes")))
        next.processes = root.value(QStringLiteral("processes")).toString().isEmpty()
                             ? QStringList{}
                             : root.value(QStringLiteral("processes")).toString().split(QLatin1Char(','), Qt::SkipEmptyParts);
}

void VrManager::detect(VrStatus &next)
{
    next.processes = matchingProcesses({QStringLiteral("wivrn"), QStringLiteral("monado"),
                                        QStringLiteral("vrcompositor"), QStringLiteral("vrmonitor"),
                                        QStringLiteral("xrizer"), QStringLiteral("opencomposite")});
    next.monado = anyProcessRunning({QStringLiteral("monado")});
    next.steamvr = anyProcessRunning({QStringLiteral("vrcompositor"), QStringLiteral("vrmonitor")});
    next.wivrn = false;

    detectOpenXr(next);
    detectOpenVr(next);
    detectWivrn(next);
    next.wivrn = next.wivrnInfo.installed || next.wivrnInfo.serverRunning;
    next.runtimeRunning = next.wivrnInfo.serverRunning || next.monado || next.steamvr;
    detectApps(next);
    if (m_probe && !m_probe->windows().isEmpty())
        next.windows = m_probe->windows();

    bool hasTestWindows = false;
    loadTestState(next, &hasTestWindows);
    // Test state can override WiVRn availability; keep the derived flags in
    // sync with the state that is actually reported.
    next.wivrn = next.wivrnInfo.installed || next.wivrnInfo.serverRunning;
    next.runtimeRunning = next.wivrnInfo.serverRunning || next.monado || next.steamvr;
    if (!hasTestWindows) {
        // KWin reports windows only while the probe is active. A test state
        // file replaces the list completely; normal operation uses the probe.
    }
    classifyWindows(next);

    next.active = next.wivrnInfo.headsetConnected || next.wivrnInfo.sessionRunning
                  || !next.apps.isEmpty() || next.monado || next.steamvr;

    if (next.apps.isEmpty()) {
        if (next.wivrnInfo.headsetConnected && next.wivrnInfo.sessionRunning)
            next.mirrorNote = QStringLiteral("WiVRn session is running; waiting for a VR game window to appear.");
        else if (next.wivrnInfo.headsetConnected)
            next.mirrorNote = QStringLiteral("Headset connected; start a VR game to create its desktop window.");
        else if (next.wivrn)
            next.mirrorNote = QStringLiteral("WiVRn is installed but the headset is not connected.");
        else
            next.mirrorNote = QStringLiteral("Start WiVRn and a VR game, or choose a display to record.");
    } else {
        auto primary = [&next]() {
            const QString appName = next.app.name;
            for (const VrWindowInfo &w : next.windows)
                if (w.mirrorCandidate && !appName.isEmpty()
                    && w.appName.compare(appName, Qt::CaseInsensitive) == 0)
                    return w;
            for (const VrWindowInfo &w : next.windows)
                if (w.mirrorCandidate)
                    return w;
            for (const VrWindowInfo &w : next.windows)
                if (w.vrCandidate)
                    return w;
            return VrWindowInfo{};
        };
        const VrWindowInfo candidate = primary();
        if (candidate.mirrorCandidate)
            next.mirrorNote = QStringLiteral("Detected mirror window candidate: %1").arg(candidate.caption);
        else
            next.mirrorNote = QStringLiteral("VR application detected. WiVRn does not create a mirror window itself; "
                                             "use the game's desktop window or capture the display.");
    }
    if (next.wivrnInfo.sessionRunning && next.wivrnInfo.availableRefreshRates.isEmpty())
        next.mirrorNote += QStringLiteral(" Headset refresh rate is not recording FPS.");
    next.eyeBufferCaptureSupported = false;
    next.eyeBufferStatus = QStringLiteral("unsupported");
    if (next.eyeBufferNote.isEmpty())
        next.eyeBufferNote = m_status.eyeBufferNote;
    if (next.eyeBufferInvestigation.isEmpty())
        next.eyeBufferInvestigation = m_status.eyeBufferInvestigation;
    next.refreshedMs = QDateTime::currentMSecsSinceEpoch();
}

void VrManager::refresh()
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    m_lastRefreshMs = now;
    VrStatus next;
    detect(next);
    const VrStatus previous = m_status;
    updateStatus(std::move(next));

    // Probe windows only when VR is active (or the user explicitly refreshes),
    // and at most once per 1.5 s so we never spam KWin scripts in the background.
    if (m_probe && VrWindowProbe::supported()
        && qEnvironmentVariableIsEmpty("NEBULA_TEST_VR_STATE_FILE")
        && (m_status.active || m_status.apps.size() > 0)
        && now - m_lastProbeMs >= 1500) {
        m_lastProbeMs = now;
        m_probe->request();
    }
    Q_UNUSED(previous);
}

void VrManager::updateStatus(VrStatus &&next)
{
    auto appKey = [](const VrAppInfo &a) {
        return QStringLiteral("%1|%2|%3").arg(a.pid).arg(a.name, a.runtime);
    };
    QSet<QString> oldApps;
    for (const VrAppInfo &a : std::as_const(m_status.apps))
        oldApps.insert(appKey(a));
    QSet<QString> newApps;
    for (const VrAppInfo &a : std::as_const(next.apps))
        newApps.insert(appKey(a));

    const bool oldHeadset = m_status.wivrnInfo.headsetConnected;
    const bool oldSession = m_status.wivrnInfo.sessionRunning;

    QStringList sigParts;
    sigParts << next.runtimeName << next.activeRuntime << next.runtimeLibrary << next.runtimeSource
             << QString::number(next.openxrLoaderAvailable) << QString::number(next.active)
             << QString::number(next.runtimeRunning) << QString::number(next.wivrn)
             << QString::number(next.monado) << QString::number(next.steamvr)
             << next.processes.join(QStringLiteral(","))
             << QString::number(next.wivrnInfo.installed)
             << QString::number(next.wivrnInfo.serverRunning)
             << QString::number(next.wivrnInfo.headsetConnected)
             << QString::number(next.wivrnInfo.sessionRunning)
             << next.wivrnInfo.headsetName << next.wivrnInfo.version << next.wivrnInfo.error
             << next.mirrorNote << QString::number(next.simulated)
             << QString::number(next.openvr.configFound) << next.openvr.runtimePath
             << QString::number(next.openvr.xrizer)
             << QString::number(next.openvr.openComposite) << QString::number(next.openvr.steamvr)
             << next.errors.join(QStringLiteral("|"))
             << next.eyeBufferStatus;
    for (const VrRuntimeInfo &r : std::as_const(next.runtimes))
        sigParts << r.name + QLatin1Char('@') + r.filePath + QString::number(r.active);
    for (const VrAppInfo &a : std::as_const(next.apps))
        sigParts << appKey(a);
    for (const VrWindowInfo &w : std::as_const(next.windows))
        sigParts << QStringLiteral("%1:%2:%3x%4:%5:%6")
                        .arg(w.id, w.caption)
                        .arg(w.width)
                        .arg(w.height)
                        .arg(w.vrCandidate)
                        .arg(w.minimized);
    const QString signature = sigParts.join(QLatin1Char('\n'));
    const bool stateChanged = signature != m_lastSignature;
    m_lastSignature = signature;

    for (const VrAppInfo &a : std::as_const(next.apps))
        if (a.pid > 0)
            m_appStart[a.pid] = a.startedMs;
    m_appNames.clear();
    for (const VrAppInfo &a : std::as_const(next.apps))
        m_appNames.insert(a.pid, a.name);

    m_status = std::move(next);

    if (oldHeadset != m_status.wivrnInfo.headsetConnected)
        emit headsetChanged(m_status.wivrnInfo.headsetConnected);
    if (oldSession != m_status.wivrnInfo.sessionRunning)
        emit sessionChanged(m_status.wivrnInfo.sessionRunning);
    for (const VrAppInfo &a : std::as_const(m_status.apps)) {
        if (!oldApps.contains(appKey(a)))
            emit appStarted(a.name, a.pid);
    }
    for (const QString &old : oldApps) {
        if (!newApps.contains(old)) {
            const QStringList parts = old.split(QLatin1Char('|'));
            emit appStopped(parts.value(1), parts.value(0).toInt());
        }
    }
    if (stateChanged)
        emit changed();
}

void VrManager::refreshSources(bool waitForProbe)
{
    if (m_probe && VrWindowProbe::supported()
        && qEnvironmentVariableIsEmpty("NEBULA_TEST_VR_STATE_FILE")) {
        const quint64 before = m_probe->generation();
        m_lastProbeMs = QDateTime::currentMSecsSinceEpoch();
        if (m_probe->request()) {
            if (waitForProbe) {
                QElapsedTimer timer;
                timer.start();
                while (timer.elapsed() < 700 && m_probe->generation() == before) {
                    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                    QThread::msleep(5);
                }
            }
        }
    }
    refresh();
    if (m_probe && !m_probe->windows().isEmpty()
        && qEnvironmentVariableIsEmpty("NEBULA_TEST_VR_STATE_FILE")) {
        // Fold the freshly received probe list into the public status without
        // waiting for the next timer tick.
        VrStatus next = m_status;
        next.windows = m_probe->windows();
        classifyWindows(next);
        updateStatus(std::move(next));
    }
    emit windowsChanged();
}

} // namespace nb
