// SPDX-License-Identifier: GPL-3.0-or-later
#include "config/SecretStore.h"

#include <QByteArray>
#include <QCryptographicHash>
#include <QProcess>
#include <QStandardPaths>
#include <QStringList>

namespace nb {
namespace {

constexpr auto kService = "nebula";

bool disabledByEnvironment()
{
    const QByteArray v = qgetenv("NEBULA_DISABLE_KEYRING").trimmed().toLower();
    return v == "1" || v == "true" || v == "yes" || v == "on";
}

QString toolPath()
{
    if (disabledByEnvironment())
        return {};
    return QStandardPaths::findExecutable(QStringLiteral("secret-tool"));
}

bool runSecretTool(const QStringList &args, const QByteArray &input,
                   QByteArray *output, QString *error)
{
    const QString tool = toolPath();
    if (tool.isEmpty()) {
        if (error)
            *error = QStringLiteral("System keyring is unavailable.");
        return false;
    }
    QProcess p;
    p.setProgram(tool);
    p.setArguments(args);
    p.start();
    if (!p.waitForStarted(2000)) {
        if (error)
            *error = QStringLiteral("Cannot start secret-tool: %1").arg(p.errorString());
        p.kill();
        return false;
    }
    if (!input.isEmpty()) {
        p.write(input);
        p.closeWriteChannel();
    }
    if (!p.waitForFinished(2500)) {
        p.kill();
        p.waitForFinished(500);
        if (error)
            *error = QStringLiteral("The system keyring did not respond.");
        return false;
    }
    if (p.exitStatus() != QProcess::NormalExit || p.exitCode() != 0) {
        if (error)
            *error = QString::fromUtf8(p.readAllStandardError()).trimmed();
        return false;
    }
    if (output)
        *output = p.readAllStandardOutput();
    return true;
}

QStringList lookupArgs(const QString &account)
{
    return {QStringLiteral("lookup"), QStringLiteral("service"), QString::fromLatin1(kService),
            QStringLiteral("account"), account};
}

} // namespace

bool SecretStore::available()
{
    return !toolPath().isEmpty();
}

QString SecretStore::accountFor(const QString &configPath, const QString &destinationId)
{
    const QByteArray raw = configPath.toUtf8() + '\n' + destinationId.toUtf8();
    const QByteArray hash = QCryptographicHash::hash(raw, QCryptographicHash::Sha256).toHex();
    return QStringLiteral("stream-") + QString::fromLatin1(hash);
}

bool SecretStore::store(const QString &account, const QString &secret, QString *error)
{
    if (account.isEmpty() || secret.isEmpty()) {
        if (error)
            *error = QStringLiteral("Nothing to store.");
        return false;
    }
    // Avoid a keyring write when the same value is already stored.
    QString existingError;
    const QString existing = lookup(account, &existingError);
    if (existing == secret)
        return true;
    const QStringList args{QStringLiteral("store"), QStringLiteral("--label"),
                           QStringLiteral("Nebula streaming key"), QStringLiteral("service"),
                           QString::fromLatin1(kService), QStringLiteral("account"), account};
    QString runError;
    if (!runSecretTool(args, secret.toUtf8(), nullptr, &runError)) {
        if (error)
            *error = runError;
        return false;
    }
    return true;
}

QString SecretStore::lookup(const QString &account, QString *error)
{
    if (account.isEmpty())
        return {};
    QByteArray out;
    QString runError;
    if (!runSecretTool(lookupArgs(account), {}, &out, &runError)) {
        if (error)
            *error = runError;
        return {};
    }
    while (out.endsWith('\n') || out.endsWith('\r'))
        out.chop(1);
    return QString::fromUtf8(out);
}

bool SecretStore::clear(const QString &account, QString *error)
{
    if (account.isEmpty())
        return true;
    const QStringList args{QStringLiteral("clear"), QStringLiteral("service"),
                           QString::fromLatin1(kService), QStringLiteral("account"), account};
    QString runError;
    if (!runSecretTool(args, {}, nullptr, &runError)) {
        // An absent entry is not an error for removal.
        if (error)
            *error = runError;
        return false;
    }
    return true;
}

} // namespace nb
