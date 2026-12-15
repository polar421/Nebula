// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/TestAuthorization.h"

#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUrl>

#include <sys/stat.h>
#include <unistd.h>

namespace nb {
namespace {

bool pathWithin(const QString &root, const QString &path)
{
    if (root.isEmpty() || path.isEmpty())
        return false;
    const QString cleanRoot = QDir::cleanPath(root);
    const QString cleanPath = QDir::cleanPath(path);
    if (cleanRoot == QLatin1String("/"))
        return cleanPath.startsWith(QLatin1Char('/'));
    return cleanPath == cleanRoot || cleanPath.startsWith(cleanRoot + QLatin1Char('/'));
}

QString canonicalOrClean(const QString &path)
{
    const QString canonical = QFileInfo(path).canonicalFilePath();
    return canonical.isEmpty() ? QDir::cleanPath(path) : canonical;
}

} // namespace

bool isLoopbackRtmpUrl(const QString &url)
{
    const QUrl parsed(url.trimmed());
    if (!parsed.isValid())
        return false;
    const QString scheme = parsed.scheme().toLower();
    if (scheme != QLatin1String("rtmp") && scheme != QLatin1String("rtmps"))
        return false;
    QString host = parsed.host().toLower();
    if (host.startsWith(QLatin1Char('[')) && host.endsWith(QLatin1Char(']')))
        host = host.mid(1, host.size() - 2);
    if (host == QLatin1String("localhost"))
        return true;
    QHostAddress address;
    return address.setAddress(host) && address.isLoopback();
}

bool isInsideTempPath(const QString &path)
{
    if (path.isEmpty())
        return false;
    const QString clean = canonicalOrClean(path);
    return pathWithin(canonicalOrClean(QDir::tempPath()), clean)
           || pathWithin(QStringLiteral("/tmp"), clean)
           || pathWithin(QStringLiteral("/var/tmp"), clean);
}

TestAuthorization TestAuthorization::fromEnvironment()
{
    TestAuthorization a;
    const QString path = qEnvironmentVariable("NEBULA_TEST_AUTHORIZATION").trimmed();
    if (path.isEmpty()) {
        a.error = QStringLiteral("Automated Testing Mode is not authorized. Set NEBULA_TEST_AUTHORIZATION to a user-created authorization file.");
        return a;
    }
    struct stat st {};
    if (::lstat(QFile::encodeName(path).constData(), &st) != 0)
        return a;
    if (!S_ISREG(st.st_mode) || S_ISLNK(st.st_mode)) {
        a.error = QStringLiteral("The test authorization must be a regular file, not a symlink.");
        return a;
    }
    if (st.st_uid != ::geteuid()) {
        a.error = QStringLiteral("The test authorization is not owned by the current user.");
        return a;
    }
    if ((st.st_mode & 0077) != 0) {
        a.error = QStringLiteral("The test authorization must not be readable by group or other users (use chmod 600).");
        return a;
    }
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly) || f.size() > 64 * 1024) {
        a.error = QStringLiteral("The test authorization could not be read.");
        return a;
    }
    QJsonParseError parse{};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &parse);
    if (parse.error != QJsonParseError::NoError || !doc.isObject()) {
        a.error = QStringLiteral("The test authorization is not valid JSON.");
        return a;
    }
    const QJsonObject o = doc.object();
    if (o.value(QStringLiteral("mode")).toString() != QLatin1String("automated-testing")) {
        a.error = QStringLiteral("The authorization mode is not automated-testing.");
        return a;
    }
    a.sessionId = o.value(QStringLiteral("session_id")).toString().trimmed();
    a.projectDir = o.value(QStringLiteral("project_dir")).toString().trimmed();
    a.expiresAt = QDateTime::fromString(o.value(QStringLiteral("expires_at")).toString(), Qt::ISODate);
    if (a.sessionId.isEmpty() || a.projectDir.isEmpty() || !a.expiresAt.isValid()) {
        a.error = QStringLiteral("The test authorization is missing session_id, project_dir or expires_at.");
        return a;
    }
    const QJsonArray ops = o.value(QStringLiteral("authorized_operations")).toArray();
    for (const QJsonValue &v : ops)
        a.operations << v.toString();
    const QJsonArray temps = o.value(QStringLiteral("temp_dirs")).toArray();
    for (const QJsonValue &v : temps) {
        const QString dir = v.toString().trimmed();
        if (!dir.isEmpty() && QDir::isAbsolutePath(dir))
            a.tempDirs << QDir::cleanPath(dir);
    }
    if (a.tempDirs.isEmpty()) {
        a.error = QStringLiteral("The test authorization must list at least one absolute temp_dirs entry.");
        return a;
    }
    const QJsonArray dests = o.value(QStringLiteral("destinations")).toArray();
    for (const QJsonValue &v : dests)
        a.destinations << v.toString();
    a.allowBuild = o.value(QStringLiteral("allow_build")).toBool(true);
    a.allowRestart = o.value(QStringLiteral("allow_restart")).toBool(true);
    a.allowAutoFix = o.value(QStringLiteral("allow_auto_fix")).toBool(true);
    a.allowGit = o.value(QStringLiteral("allow_git")).toBool(false);
    a.allowCodeEdits = o.value(QStringLiteral("allow_code_edits")).toBool(true);
    a.valid = true;
    return a;
}

bool TestAuthorization::active() const
{
    return valid && expiresAt.isValid() && QDateTime::currentDateTimeUtc() < expiresAt.toUTC();
}

bool TestAuthorization::allowsOperation(const QString &operation) const
{
    if (!active())
        return false;
    return operations.contains(operation) || operations.contains(QStringLiteral("all-test"));
}

bool TestAuthorization::allowsPath(const QString &path) const
{
    if (!active())
        return false;
    const QString target = canonicalOrClean(path);
    for (const QString &dir : tempDirs) {
        if (pathWithin(canonicalOrClean(dir), target))
            return true;
    }
    return false;
}

QString TestAuthorization::summary() const
{
    if (!valid)
        return QStringLiteral("Automated Testing Mode: inactive (%1)").arg(error);
    if (!active())
        return QStringLiteral("Automated Testing Mode: expired at %1").arg(expiresAt.toString(Qt::ISODate));
    return QStringLiteral("Automated Testing Mode: active session %1 until %2")
        .arg(sessionId, expiresAt.toString(Qt::ISODate));
}

} // namespace nb
