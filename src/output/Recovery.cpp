// SPDX-License-Identifier: GPL-3.0-or-later
#include "output/Recovery.h"

#include "core/Core.h"
#include "output/Remux.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>

namespace nb {

QString journalPathFor(const QString &videoPath)
{
    QFileInfo fi(videoPath);
    return fi.absolutePath() + QLatin1Char('/') + fi.completeBaseName()
           + QStringLiteral(".nebula.json");
}

bool writeJournal(const QString &videoPath, const QJsonObject &extra, QString *error)
{
    QJsonObject o = extra;
    o.insert(QStringLiteral("version"), 1);
    o.insert(QStringLiteral("state"), QStringLiteral("recording"));
    o.insert(QStringLiteral("started_at"), QDateTime::currentDateTime().toString(Qt::ISODate));
    o.insert(QStringLiteral("file"), QFileInfo(videoPath).fileName());
    const QString path = journalPathFor(videoPath);
    if (!writeFileAtomic(path, QJsonDocument(o).toJson(QJsonDocument::Indented), 0600)) {
        if (error)
            *error = QStringLiteral("Cannot write the recovery journal %1").arg(path);
        return false;
    }
    return true;
}

QJsonObject readJournal(const QString &videoPath)
{
    QFile f(journalPathFor(videoPath));
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QJsonDocument::fromJson(f.readAll()).object();
}

bool clearJournal(const QString &videoPath)
{
    return QFile::remove(journalPathFor(videoPath));
}

QVector<RecoveryItem> scanRecoverable(const QString &dir)
{
    QVector<RecoveryItem> items;
    const QFileInfoList journals =
        QDir(dir).entryInfoList({QStringLiteral("*.nebula.json")}, QDir::Files);
    for (const QFileInfo &jf : journals) {
        QFile f(jf.absoluteFilePath());
        if (!f.open(QIODevice::ReadOnly))
            continue;
        const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
        if (o.value(QStringLiteral("state")).toString() != QStringLiteral("recording"))
            continue;
        const QString name = o.value(QStringLiteral("file")).toString();
        const QString video = jf.absolutePath() + QLatin1Char('/') + name;
        if (!QFileInfo::exists(video))
            continue;
        RecoveryItem item;
        item.journalPath = jf.absoluteFilePath();
        item.videoPath = video;
        item.state = QStringLiteral("recording");
        item.startedAt = QDateTime::fromString(o.value(QStringLiteral("started_at")).toString(),
                                              Qt::ISODate);
        item.size = QFileInfo(video).size();
        if (item.size <= 0)
            continue;
        items.append(item);
    }
    return items;
}

bool recoverItem(const RecoveryItem &item, QString *recoveredPath, QString *error)
{
    QString err;
    const QString recovered = QFileInfo(item.videoPath).absolutePath() + QLatin1Char('/')
                              + QFileInfo(item.videoPath).completeBaseName()
                              + QStringLiteral(" (recovered).mkv");
    if (!remuxFile(item.videoPath, recovered, QStringLiteral("matroska"), &err)) {
        if (error)
            *error = err;
        return false;
    }
    QJsonObject journal = readJournal(item.videoPath);
    journal.insert(QStringLiteral("state"), QStringLiteral("recovered"));
    journal.insert(QStringLiteral("recovered_file"), QFileInfo(recovered).fileName());
    writeFileAtomic(item.journalPath, QJsonDocument(journal).toJson(QJsonDocument::Indented), 0600);
    if (recoveredPath)
        *recoveredPath = recovered;
    logInfo(QStringLiteral("recovery"), QStringLiteral("repaired %1").arg(item.videoPath));
    return true;
}

} // namespace nb
