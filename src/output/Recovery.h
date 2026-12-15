// SPDX-License-Identifier: GPL-3.0-or-later
// Crash safety. Every recording writes a small journal next to the video. A
// journal that is still "recording" after a restart means the app or the
// machine died; the MKV is then repaired by remuxing it into a fresh file that
// has a proper index.
#pragma once

#include <QDateTime>
#include <QJsonObject>
#include <QString>
#include <QVector>

namespace nb {

struct RecoveryItem {
    QString journalPath;
    QString videoPath;
    QString state;
    QDateTime startedAt;
    qint64 size = 0;
    QString error;
};

QString journalPathFor(const QString &videoPath);
bool writeJournal(const QString &videoPath, const QJsonObject &extra, QString *error = nullptr);
bool clearJournal(const QString &videoPath);
QJsonObject readJournal(const QString &videoPath);

// Journals in dir whose state is "recording" and whose video file exists.
QVector<RecoveryItem> scanRecoverable(const QString &dir);

// Remuxes the crashed file into "<name> (recovered).mkv" and marks the journal.
bool recoverItem(const RecoveryItem &item, QString *recoveredPath, QString *error);

} // namespace nb
