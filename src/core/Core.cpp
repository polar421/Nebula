// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/Core.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutex>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTextStream>
#include <QThread>

#include <cmath>
#include <cstdio>
#include <cstring>

extern "C" {
#include <libavutil/log.h>
}

namespace nb {
namespace {

QMutex g_logMutex;
QStringList g_logSecrets;
QStringList g_logs;
QString g_logPath;
constexpr int kMaxLogLines = 4000;

// CPU sampling state
QMutex g_cpuMutex;
quint64 g_prevIdle = 0;
quint64 g_prevTotal = 0;
bool g_haveCpuSample = false;

void rotateIfNeeded(const QString &path)
{
    QFileInfo fi(path);
    if (fi.size() > 5 * 1024 * 1024) {
        QFile::remove(path + QStringLiteral(".1"));
        QFile::rename(path, path + QStringLiteral(".1"));
    }
}

void writeToDisk(const QString &line)
{
    if (g_logPath.isEmpty())
        return;
    rotateIfNeeded(g_logPath);
    QFile f(g_logPath);
    if (f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        QTextStream ts(&f);
        ts << line << '\n';
    }
}

QString standardDir(QStandardPaths::StandardLocation type, const QString &suffix)
{
    QString base = QStandardPaths::writableLocation(type);
    if (base.isEmpty())
        base = QDir::homePath() + QStringLiteral("/.local/share");
    return base + QLatin1Char('/') + suffix;
}

} // namespace

void setLogSecret(const QString &secret)
{
    setLogSecrets(secret.trimmed().isEmpty() ? QStringList() : QStringList{secret});
}

void setLogSecrets(const QStringList &secrets)
{
    QMutexLocker lock(&g_logMutex);
    g_logSecrets.clear();
    for (const QString &s : secrets) {
        if (!s.trimmed().isEmpty() && !g_logSecrets.contains(s))
            g_logSecrets.append(s);
    }
}

void installLogHandler()
{
    ensureDir(stateDir());
    // Encoder libraries are chatty; keep only real errors on stderr.
    av_log_set_level(AV_LOG_ERROR);
    g_logPath = stateDir() + QStringLiteral("/nebula.log");

    static bool installed = false;
    if (installed)
        return;
    installed = true;

    qSetMessagePattern(QStringLiteral("%{time hh:mm:ss.zzz} %{type} %{message}"));
    qInstallMessageHandler([](QtMsgType type, const QMessageLogContext &ctx, const QString &msg) {
        Q_UNUSED(ctx);
        QString level;
        switch (type) {
        case QtDebugMsg: level = QStringLiteral("DEBUG"); break;
        case QtInfoMsg: level = QStringLiteral("INFO "); break;
        case QtWarningMsg: level = QStringLiteral("WARN "); break;
        case QtCriticalMsg: level = QStringLiteral("ERROR"); break;
        case QtFatalMsg: level = QStringLiteral("FATAL"); break;
        }
        QString safe = QDateTime::currentDateTime().toString(Qt::ISODateWithMs)
                       + QLatin1Char(' ') + level + QLatin1Char(' ') + msg;
        {
            QMutexLocker lock(&g_logMutex);
            for (const QString &secret : g_logSecrets)
                safe.replace(secret, QStringLiteral("<redacted>"));
        }
        static const QRegularExpression streamUrl(QStringLiteral(R"(rtmps?://[^\s\"']+)"),
                                                  QRegularExpression::CaseInsensitiveOption);
        safe.replace(streamUrl, QStringLiteral("<stream-url>"));
        {
            QMutexLocker lock(&g_logMutex);
            g_logs.append(safe);
            if (g_logs.size() > kMaxLogLines)
                g_logs.removeFirst();
        }
        writeToDisk(safe);
        fprintf(stderr, "%s\n", safe.toLocal8Bit().constData());
        fflush(stderr);
        if (type == QtFatalMsg)
            abort();
    });
    qInfo().noquote() << "log file:" << g_logPath;
}

QString logFilePath()
{
    return g_logPath;
}

QStringList recentLogs()
{
    QMutexLocker lock(&g_logMutex);
    return g_logs;
}

void logInfo(const QString &tag, const QString &message)
{
    qInfo().noquote() << '[' << tag << ']' << message;
}
void logWarn(const QString &tag, const QString &message)
{
    qWarning().noquote() << '[' << tag << ']' << message;
}
void logError(const QString &tag, const QString &message)
{
    qCritical().noquote() << '[' << tag << ']' << message;
}

QString configDir()
{
    return standardDir(QStandardPaths::GenericConfigLocation, QStringLiteral("nebula"));
}

QString configFilePath()
{
    return configDir() + QStringLiteral("/settings.json");
}

QString stateDir()
{
    QString base = QStandardPaths::writableLocation(QStandardPaths::GenericStateLocation);
    if (base.isEmpty())
        base = QDir::homePath() + QStringLiteral("/.local/state");
    return base + QStringLiteral("/nebula");
}

QString defaultRecordingsDir()
{
    QString vids = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
    if (vids.isEmpty())
        vids = QDir::homePath() + QStringLiteral("/Videos");
    return vids + QStringLiteral("/Nebula");
}

QString defaultScreenshotsDir()
{
    QString pics = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    if (pics.isEmpty())
        pics = QDir::homePath() + QStringLiteral("/Pictures");
    return pics + QStringLiteral("/Nebula");
}

bool ensureDir(const QString &path)
{
    QDir d(path);
    return d.exists() || d.mkpath(QStringLiteral("."));
}

bool writeFileAtomic(const QString &path, const QByteArray &data, int mode)
{
    ensureDir(QFileInfo(path).absolutePath());
    const QString tmp = path + QStringLiteral(".tmp");
    QFile f(tmp);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    if (f.write(data) != data.size()) {
        f.close();
        QFile::remove(tmp);
        return false;
    }
    f.close();
    QFile::remove(path);
    if (!f.rename(path))
        return false;

    QFileDevice::Permissions perms;
    if (mode & 0400)
        perms |= QFileDevice::ReadOwner;
    if (mode & 0200)
        perms |= QFileDevice::WriteOwner;
    if (mode & 0100)
        perms |= QFileDevice::ExeOwner;
    if (mode & 0040)
        perms |= QFileDevice::ReadGroup;
    if (mode & 0004)
        perms |= QFileDevice::ReadOther;
    if (mode & 0020)
        perms |= QFileDevice::WriteGroup;
    if (mode & 0002)
        perms |= QFileDevice::WriteOther;
    if (perms == QFileDevice::Permissions())
        perms = QFileDevice::ReadOwner | QFileDevice::WriteOwner;
    QFile::setPermissions(path, perms);
    return true;
}

QString humanBytes(qint64 bytes)
{
    if (bytes < 0)
        return QStringLiteral("--");
    static const char *units[] = {"B", "KB", "MB", "GB", "TB"};
    double v = double(bytes);
    int u = 0;
    while (v >= 1024.0 && u < 4) {
        v /= 1024.0;
        ++u;
    }
    return QString::number(v, 'f', v >= 100 || u == 0 ? 0 : 1) + QLatin1Char(' ') + units[u];
}

QString humanBitrate(int kbps)
{
    if (kbps <= 0)
        return QStringLiteral("--");
    if (kbps >= 1000)
        return QString::number(kbps / 1000.0, 'f', kbps >= 10000 ? 1 : 2) + QStringLiteral(" Mbit/s");
    return QString::number(kbps) + QStringLiteral(" kbit/s");
}

QString humanDuration(qint64 seconds)
{
    if (seconds < 0)
        seconds = 0;
    const qint64 h = seconds / 3600;
    const qint64 m = (seconds % 3600) / 60;
    const qint64 s = seconds % 60;
    return QStringLiteral("%1:%2:%3")
        .arg(h, 2, 10, QLatin1Char('0'))
        .arg(m, 2, 10, QLatin1Char('0'))
        .arg(s, 2, 10, QLatin1Char('0'));
}

QString timestampSlug(const QDateTime &dt)
{
    return dt.toString(QStringLiteral("yyyy-MM-dd_HH-mm-ss"));
}

QString recordingFileName(const QString &prefix, const QString &suffix, const QDateTime &dt)
{
    return dt.toString(QStringLiteral("yyyy-MM-dd_HH-mm-ss")) + QLatin1Char('_')
           + prefix + QLatin1Char('.') + suffix;
}

double cpuUsagePercent()
{
    QFile f(QStringLiteral("/proc/stat"));
    if (!f.open(QIODevice::ReadOnly))
        return 0.0;
    const QByteArray line = f.readLine();
    const QList<QByteArray> parts = line.simplified().split(' ');
    if (parts.size() < 5)
        return 0.0;
    quint64 total = 0;
    for (int i = 1; i < parts.size(); ++i)
        total += parts.at(i).toULongLong();
    // idle + iowait
    const quint64 idle = parts.at(4).toULongLong()
                         + (parts.size() > 5 ? parts.at(5).toULongLong() : 0);

    QMutexLocker lock(&g_cpuMutex);
    double usage = 0.0;
    if (g_haveCpuSample && total > g_prevTotal) {
        const double dTotal = double(total - g_prevTotal);
        const double dIdle = double(idle >= g_prevIdle ? idle - g_prevIdle : 0);
        usage = (1.0 - dIdle / dTotal) * 100.0;
    }
    g_prevTotal = total;
    g_prevIdle = idle;
    g_haveCpuSample = true;
    return std::clamp(usage, 0.0, 100.0);
}

namespace {

// procfs files report a size of zero, so atEnd() is true before the first read
// and every line must come from one readAll().
qint64 meminfoValue(const char *key)
{
    QFile f(QStringLiteral("/proc/meminfo"));
    if (!f.open(QIODevice::ReadOnly))
        return 0;
    const QByteArray data = f.readAll();
    const QList<QByteArray> lines = data.split('\n');
    for (const QByteArray &line : lines) {
        if (line.startsWith(key))
            return line.mid(int(qstrlen(key))).simplified().split(' ').value(0).toLongLong();
    }
    return 0;
}

} // namespace

qint64 memoryTotalKb()
{
    return meminfoValue("MemTotal:");
}

qint64 memoryAvailableKb()
{
    return meminfoValue("MemAvailable:");
}

QStringList processNames()
{
    QStringList names;
    const QStringList entries = QDir(QStringLiteral("/proc")).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    names.reserve(entries.size());
    for (const QString &e : entries) {
        bool ok = false;
        e.toInt(&ok);
        if (!ok)
            continue;
        QFile f(QStringLiteral("/proc/") + e + QStringLiteral("/comm"));
        if (f.open(QIODevice::ReadOnly)) {
            const QString name = QString::fromUtf8(f.readLine()).trimmed().toLower();
            if (!name.isEmpty())
                names.append(name);
        }
    }
    return names;
}

bool anyProcessRunning(const QStringList &needles)
{
    const QStringList running = processNames();
    for (const QString &n : needles) {
        const QString needle = n.toLower();
        for (const QString &r : running) {
            if (r.contains(needle))
                return true;
        }
    }
    return false;
}

QStringList matchingProcesses(const QStringList &needles)
{
    QStringList hits;
    const QStringList running = processNames();
    for (const QString &r : running) {
        for (const QString &n : needles) {
            if (r.contains(n.toLower())) {
                if (!hits.contains(r))
                    hits.append(r);
                break;
            }
        }
    }
    hits.sort();
    return hits;
}

} // namespace nb
