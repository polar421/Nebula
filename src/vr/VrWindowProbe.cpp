// SPDX-License-Identifier: GPL-3.0-or-later
#include "vr/VrWindowProbe.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusReply>
#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStandardPaths>
#include <QStringList>

namespace nb {
namespace {

bool kdeWayland()
{
    auto *gui = qobject_cast<QGuiApplication *>(QCoreApplication::instance());
    if (!gui)
        return false;
    const QString desktop = qEnvironmentVariable("XDG_CURRENT_DESKTOP");
    return gui->platformName().startsWith(QStringLiteral("wayland"))
           && (desktop.contains(QStringLiteral("KDE"), Qt::CaseInsensitive)
               || qEnvironmentVariableIsSet("KDE_FULL_SESSION"));
}

} // namespace

VrWindowProbe::VrWindowProbe(QObject *parent)
    : QObject(parent)
{
    if (supported())
        ensureRegistered();
}

VrWindowProbe::~VrWindowProbe()
{
    cleanup();
}

bool VrWindowProbe::supported()
{
    return kdeWayland();
}

QString VrWindowProbe::scriptPath() const
{
    QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (runtime.isEmpty())
        runtime = QDir::tempPath();
    return QDir(runtime).filePath(QStringLiteral("nebula-vr-window-probe.js"));
}

bool VrWindowProbe::ensureRegistered()
{
    if (m_registered)
        return true;
    if (!QDBusConnection::sessionBus().isConnected()) {
        m_lastError = QStringLiteral("The session bus is not available.");
        return false;
    }
    QStringList names{QStringLiteral("io.github.nebula.VRWindowProbe")};
    names << QStringLiteral("io.github.nebula.VRWindowProbe.p%1")
                 .arg(QCoreApplication::applicationPid());
    for (const QString &name : names) {
        if (!QDBusConnection::sessionBus().registerService(name))
            continue;
        if (!QDBusConnection::sessionBus().registerObject(
                QStringLiteral("/VRWindowProbe"), this,
                QDBusConnection::ExportAllSlots)) {
            QDBusConnection::sessionBus().unregisterService(name);
            continue;
        }
        m_service = name;
        m_registered = true;
        return true;
    }
    m_lastError = QStringLiteral("Could not register the KWin window probe on the session bus.");
    return false;
}

bool VrWindowProbe::request()
{
    if (!supported())
        return false;
    if (!ensureRegistered())
        return false;

    const QString path = scriptPath();
    const QString service = m_service;
    // KWin scripting has a plain JS environment. Build JSON by hand so the
    // probe does not depend on JSON.stringify being present in KWin's engine.
    const QString script = QStringLiteral(
        "function esc(v) {\n"
        "  return String(v).replace(/\\\\/g, \"\\\\\\\\\").replace(/\"/g, \"\\\\\\\"\")\n"
        "      .replace(/\\n/g, \"\\\\n\").replace(/\\r/g, \"\\\\r\");\n"
        "}\n"
        "function probe() {\n"
        "  var parts = [];\n"
        "  var ws = workspace.windowList();\n"
        "  for (var i = 0; i < ws.length; ++i) {\n"
        "    var w = ws[i];\n"
        "    if (!w) continue;\n"
        "    if (String(w.resourceClass) === \"nebula\") continue;\n"
        "    var g = w.frameGeometry;\n"
        "    parts.push('{\"id\":\"' + esc(w.internalId || \"\") + '\",\"caption\":\"' + esc(w.caption || \"\")\n"
        "      + '\",\"resource_class\":\"' + esc(w.resourceClass || \"\") + '\",\"pid\":' + (Number(w.pid) || 0)\n"
        "      + ',\"x\":' + (g ? Math.round(g.x) : 0) + ',\"y\":' + (g ? Math.round(g.y) : 0)\n"
        "      + ',\"width\":' + (g ? Math.round(g.width) : 0) + ',\"height\":' + (g ? Math.round(g.height) : 0)\n"
        "      + ',\"minimized\":' + (w.minimized ? \"true\" : \"false\")\n"
        "      + ',\"keep_above\":' + (w.keepAbove ? \"true\" : \"false\")\n"
        "      + ',\"skip_taskbar\":' + (w.skipTaskbar ? \"true\" : \"false\") + '}');\n"
        "  }\n"
        "  callDBus(\"%1\", \"/VRWindowProbe\", \"io.github.nebula.VRWindowProbe\", \"reportWindows\", \"[\" + parts.join(\",\") + \"]\");\n"
        "}\n"
        "probe();\n")
                             .arg(service);

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        m_lastError = QStringLiteral("Could not write the KWin window probe script.");
        return false;
    }
    file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    if (file.write(script.toUtf8()) < 0) {
        m_lastError = QStringLiteral("Could not write the KWin window probe script.");
        return false;
    }
    file.close();

    QDBusInterface scripting(QStringLiteral("org.kde.KWin"), QStringLiteral("/Scripting"),
                             QStringLiteral("org.kde.kwin.Scripting"),
                             QDBusConnection::sessionBus());
    scripting.setTimeout(1200);
    if (!scripting.isValid()) {
        m_lastError = QStringLiteral("KWin scripting is not available on this desktop.");
        return false;
    }
    scripting.call(QStringLiteral("unloadScript"), m_plugin);
    const QDBusReply<int> loaded = scripting.call(QStringLiteral("loadScript"), path, m_plugin);
    if (!loaded.isValid() || loaded.value() < 0) {
        m_lastError = loaded.isValid()
                          ? QStringLiteral("KWin refused the VR window probe script.")
                          : loaded.error().message();
        return false;
    }
    scripting.call(QStringLiteral("start"));
    m_lastError.clear();
    return true;
}

void VrWindowProbe::reportWindows(const QString &json)
{
    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8());
    if (!doc.isArray()) {
        m_lastError = QStringLiteral("KWin sent an invalid window list.");
        return;
    }
    QVector<VrWindowInfo> list;
    for (const QJsonValue &v : doc.array()) {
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
        if (w.caption.isEmpty() && w.resourceClass.isEmpty())
            continue;
        if (w.width <= 0 || w.height <= 0)
            continue;
        list.append(w);
    }
    m_windows = list;
    ++m_generation;
    m_lastError.clear();
    emit windowsUpdated();
}

void VrWindowProbe::cleanup()
{
    if (!supported())
        return;
    QDBusInterface scripting(QStringLiteral("org.kde.KWin"), QStringLiteral("/Scripting"),
                             QStringLiteral("org.kde.kwin.Scripting"),
                             QDBusConnection::sessionBus());
    if (scripting.isValid())
        scripting.call(QStringLiteral("unloadScript"), m_plugin);
    QFile::remove(scriptPath());
    if (m_registered && !m_service.isEmpty()) {
        QDBusConnection::sessionBus().unregisterObject(QStringLiteral("/VRWindowProbe"));
        QDBusConnection::sessionBus().unregisterService(m_service);
        m_registered = false;
    }
}

} // namespace nb
