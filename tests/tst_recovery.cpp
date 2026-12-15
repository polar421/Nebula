// SPDX-License-Identifier: GPL-3.0-or-later
// Crash recovery with a real killed process: the journal must survive SIGKILL,
// the file must be found, and the remux must produce a playable recording.
#include "core/Core.h"
#include "output/Recovery.h"
#include "output/Remux.h"

#include <QFile>
#include <QElapsedTimer>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

using namespace nb;

#ifndef NEBULA_BIN
#define NEBULA_BIN "nebula"
#endif

class TestRecovery : public QObject {
    Q_OBJECT
private slots:
    void journalPathIsSibling()
    {
        const QString path = journalPathFor(QStringLiteral("/tmp/a/b.mkv"));
        QCOMPARE(path, QStringLiteral("/tmp/a/b.nebula.json"));
    }

    void brokenJournalIsIgnored()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString video = dir.path() + QStringLiteral("/broken.mkv");
        QFile v(video);
        QVERIFY(v.open(QIODevice::WriteOnly));
        v.write("not a video");
        v.close();

        QFile j(journalPathFor(video));
        QVERIFY(j.open(QIODevice::WriteOnly));
        j.write("{ this is not json");
        j.close();

        QVERIFY(scanRecoverable(dir.path()).isEmpty());
    }

    void killedRecordingIsRecovered()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());

        QProcess child;
        child.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        child.start(QString::fromUtf8(NEBULA_BIN),
                    {QStringLiteral("--crash-writer"), QStringLiteral("--output"), dir.path(),
                     QStringLiteral("--seconds"), QStringLiteral("60")});
        QVERIFY2(child.waitForStarted(5000), "could not start the crash writer");

        // Wait until the journal exists and the muxer has flushed real packets,
        // then kill it the way an outage would: no chance to clean up.
        QElapsedTimer timer;
        timer.start();
        QString crashed;
        while (timer.elapsed() < 20000) {
            const QVector<RecoveryItem> found = scanRecoverable(dir.path());
            if (!found.isEmpty() && QFileInfo(found.first().videoPath).size() > 4096) {
                crashed = found.first().videoPath;
                break;
            }
            QTest::qWait(100);
        }
        QVERIFY2(!crashed.isEmpty(), "the crash writer never produced data");
        child.kill();
        QVERIFY(child.waitForFinished(5000));

        const QVector<RecoveryItem> items = scanRecoverable(dir.path());
        QVERIFY2(items.size() == 1, qPrintable(QStringLiteral("found %1 journals").arg(items.size())));
        if (items.isEmpty())
            return;
        QCOMPARE(items.first().state, QStringLiteral("recording"));
        QVERIFY(QFileInfo::exists(items.first().videoPath));

        QString recovered;
        QString error;
        QVERIFY2(recoverItem(items.first(), &recovered, &error), qPrintable(error));
        QVERIFY(QFileInfo::exists(recovered));
        QVERIFY(recovered.contains(QStringLiteral("recovered")));

        const MediaInfo info = probeMedia(recovered);
        QVERIFY2(info.valid, qPrintable(info.error));
        QVERIFY2(info.durationMs > 500,
                 qPrintable(QStringLiteral("recovered only %1 ms").arg(info.durationMs)));
        QCOMPARE(info.width, 1280);
        QCOMPARE(info.height, 720);

        // The repaired journal must not be offered again.
        QVERIFY(scanRecoverable(dir.path()).isEmpty());
        QCOMPARE(readJournal(items.first().videoPath).value(QStringLiteral("state")).toString(),
                 QStringLiteral("recovered"));
    }
};

QTEST_GUILESS_MAIN(TestRecovery)
#include "tst_recovery.moc"
