// SPDX-License-Identifier: GPL-3.0-or-later
#include "overlay/KWinCaptureRule.h"

#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusReply>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QSettings>
#include <QStandardPaths>
#include <QStringList>

namespace nb {
namespace {

const QString kGroup = QStringLiteral("nebula-overlay-hide-from-capture");
const QString kScriptPlugin = QStringLiteral("nebula-overlay-capture");
const QString kRulesFile = QStringLiteral("kwinrulesrc");

QString rulesPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::ConfigLocation)
           + QLatin1Char('/') + kRulesFile;
}

QString scriptPath()
{
    QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (runtime.isEmpty())
        runtime = QDir::tempPath();
    return QDir(runtime).filePath(QStringLiteral("nebula-overlay-capture.js"));
}

bool kdeWayland()
{
    const QString desktop = qEnvironmentVariable("XDG_CURRENT_DESKTOP");
    return QGuiApplication::platformName().startsWith(QStringLiteral("wayland"))
           && (desktop.contains(QStringLiteral("KDE"), Qt::CaseInsensitive)
               || qEnvironmentVariableIsSet("KDE_FULL_SESSION"));
}

// Remove the rule written by older Nebula builds. It could not match a
// layer-shell surface by title and could exclude the main window instead.
void removeLegacyRule()
{
    const QString path = rulesPath();
    if (!QFileInfo::exists(path))
        return;
    QSettings s(path, QSettings::IniFormat);
    if (!s.childGroups().contains(kGroup))
        return;
    s.remove(kGroup);
    s.beginGroup(QStringLiteral("General"));
    for (const QString &key : {QStringLiteral("rules"), QStringLiteral("Order")}) {
        QStringList list = s.value(key).toString().split(QLatin1Char(','), Qt::SkipEmptyParts);
        list.removeAll(kGroup);
        s.setValue(key, list.join(QLatin1Char(',')));
    }
    s.endGroup();
    s.sync();
    QDBusConnection::sessionBus().send(QDBusMessage::createMethodCall(
        QStringLiteral("org.kde.KWin"), QStringLiteral("/KWin"),
        QStringLiteral("org.kde.KWin"), QStringLiteral("reconfigure")));
}

bool runKWinScript(bool enabled, QString *error)
{
    const QString path = scriptPath();
    const QString script = QStringLiteral(
        "var enabled = %1;\n"
        "var windows = workspace.windowList();\n"
        "for (var i = 0; i < windows.length; ++i) {\n"
        "    var w = windows[i];\n"
        "    if (w.resourceClass === \"nebula\" &&\n"
        "        (w.caption === \"\" || w.caption === \"Nebula Overlay\")) {\n"
        "        w.excludeFromCapture = enabled;\n"
        "        console.info(\"NEBULA_CAPTURE\", enabled ? \"hidden\" : \"visible\", w.layer);\n"
        "    }\n"
        "}\n")
                           .arg(enabled ? QStringLiteral("true") : QStringLiteral("false"));

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error)
            *error = QStringLiteral("Could not write the KWin script to %1.").arg(path);
        return false;
    }
    file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    if (file.write(script.toUtf8()) < 0) {
        if (error)
            *error = QStringLiteral("Could not write the KWin script to %1.").arg(path);
        return false;
    }
    file.close();

    if (!QDBusConnection::sessionBus().isConnected()) {
        if (error)
            *error = QStringLiteral("The KDE session bus is not available.");
        return false;
    }

    QDBusInterface scripting(QStringLiteral("org.kde.KWin"), QStringLiteral("/Scripting"),
                             QStringLiteral("org.kde.kwin.Scripting"),
                             QDBusConnection::sessionBus());
    scripting.setTimeout(1500);
    if (!scripting.isValid()) {
        if (error)
            *error = QStringLiteral("KWin scripting is not available on this desktop.");
        return false;
    }

    scripting.call(QStringLiteral("unloadScript"), kScriptPlugin);
    const QDBusReply<int> loaded = scripting.call(QStringLiteral("loadScript"), path, kScriptPlugin);
    if (!loaded.isValid() || loaded.value() < 0) {
        if (error) {
            *error = loaded.isValid()
                         ? QStringLiteral("KWin refused the overlay capture script.")
                         : loaded.error().message();
        }
        return false;
    }
    scripting.call(QStringLiteral("start"));
    return true;
}

} // namespace

bool KWinCaptureRule::supported()
{
    return kdeWayland();
}

QString KWinCaptureRule::statusText(bool enabled)
{
    if (!supported())
        return QStringLiteral("Only KDE Plasma Wayland can hide the overlay from capture.");
    return enabled
               ? QStringLiteral("KWin script: Nebula Overlay is hidden from screenshots and recordings.")
               : QStringLiteral("KWin script: Nebula Overlay is visible to screen capture.");
}

bool KWinCaptureRule::setEnabled(bool enabled, QString *error)
{
    if (!supported()) {
        if (error)
            *error = QStringLiteral("Hiding the overlay from capture needs KDE Plasma Wayland.");
        return false;
    }
    removeLegacyRule();
    return runKWinScript(enabled, error);
}

void KWinCaptureRule::refresh(bool enabled)
{
    if (supported())
        runKWinScript(enabled, nullptr);
}

void KWinCaptureRule::cleanup()
{
    if (!supported())
        return;
    QDBusInterface scripting(QStringLiteral("org.kde.KWin"), QStringLiteral("/Scripting"),
                             QStringLiteral("org.kde.kwin.Scripting"),
                             QDBusConnection::sessionBus());
    if (scripting.isValid())
        scripting.call(QStringLiteral("unloadScript"), kScriptPlugin);
    QFile::remove(scriptPath());
}

} // namespace nb
