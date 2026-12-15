// SPDX-License-Identifier: GPL-3.0-or-later
// Nebula - Linux recording and streaming
#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QString>
#include <QStringList>

namespace nb {

// ---------------------------------------------------------------- logging ---
void installLogHandler();
QString logFilePath();
// Removes these secrets and RTMP URLs from every log line (memory, file and stderr).
void setLogSecret(const QString &secret);
void setLogSecrets(const QStringList &secrets);
QStringList recentLogs();
void logInfo(const QString &tag, const QString &message);
void logWarn(const QString &tag, const QString &message);
void logError(const QString &tag, const QString &message);

// ------------------------------------------------------------------ paths ---
QString configDir();
QString configFilePath();
QString stateDir();
QString defaultRecordingsDir();
QString defaultScreenshotsDir();
bool ensureDir(const QString &path);
bool writeFileAtomic(const QString &path, const QByteArray &data, int mode = 0600);

// ---------------------------------------------------------------- display ---
QString humanBytes(qint64 bytes);
QString humanBitrate(int kbps);        // "12.0 Mbit/s"
QString humanDuration(qint64 seconds); // "01:02:03"
QString timestampSlug(const QDateTime &dt = QDateTime::currentDateTime());
QString recordingFileName(const QString &prefix, const QString &suffix,
                          const QDateTime &dt = QDateTime::currentDateTime());

// ------------------------------------------------------------ system info ---
double cpuUsagePercent();      // sampled since the previous call
qint64 memoryTotalKb();
qint64 memoryAvailableKb();
QStringList processNames();    // running process names, lower case
bool anyProcessRunning(const QStringList &names);
QStringList matchingProcesses(const QStringList &names); // human readable matches

} // namespace nb
