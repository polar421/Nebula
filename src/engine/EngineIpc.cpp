// SPDX-License-Identifier: GPL-3.0-or-later
#include "engine/EngineIpc.h"

#include "app/AppController.h"
#include "control/Control.h"
#include "mcp/McpServer.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPointer>
#include <QSocketNotifier>
#include <QStandardPaths>

#include <cstdio>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

namespace nb {
namespace {

constexpr int kProtocolVersion = 1;
constexpr qint64 kMaxHandshakeBytes = 64 * 1024;

bool peerIsSameUser(QLocalSocket *socket)
{
    if (!socket)
        return false;
    const qintptr fd = socket->socketDescriptor();
    if (fd < 0)
        return false;
    struct ucred cred {};
    socklen_t len = sizeof cred;
    if (::getsockopt(int(fd), SOL_SOCKET, SO_PEERCRED, &cred, &len) != 0)
        return false;
    return cred.uid == ::geteuid();
}

QJsonObject errorReply(const QString &message)
{
    return QJsonObject{{QStringLiteral("type"), QStringLiteral("error")},
                       {QStringLiteral("ok"), false},
                       {QStringLiteral("error"), message}};
}

void writeLine(QLocalSocket *socket, const QJsonObject &object)
{
    if (!socket)
        return;
    socket->write(QJsonDocument(object).toJson(QJsonDocument::Compact) + '\n');
    socket->flush();
}

} // namespace

QString engineSocketPath()
{
    QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (runtime.isEmpty())
        runtime = QDir::tempPath();
    return QDir(runtime).filePath(QStringLiteral("nebula-engine-%1.sock").arg(::geteuid()));
}

bool engineIsRunning()
{
    bool running = false;
    probeEngine(&running);
    return running;
}

bool probeEngine(bool *alreadyRunning, QString *error)
{
    if (alreadyRunning)
        *alreadyRunning = false;
    const QString path = engineSocketPath();
    if (!QFileInfo::exists(path)) {
        if (error)
            *error = QStringLiteral("No running Nebula engine was found.");
        return false;
    }
    QLocalSocket probe;
    probe.connectToServer(path);
    if (!probe.waitForConnected(350)) {
        if (error)
            *error = QStringLiteral("No running Nebula engine answered.");
        return false;
    }
    if (alreadyRunning)
        *alreadyRunning = true;
    probe.disconnectFromServer();
    if (error)
        error->clear();
    return true;
}

EngineIpcServer::EngineIpcServer(AppController *app, QObject *parent)
    : QObject(parent)
    , m_app(app)
{
}

EngineIpcServer::~EngineIpcServer()
{
    stop();
}

bool EngineIpcServer::running() const
{
    return m_server != nullptr;
}

bool EngineIpcServer::start(QString *error)
{
    if (m_server)
        return true;
    const QString path = engineSocketPath();
    if (QFileInfo::exists(path)) {
        QLocalSocket probe;
        probe.connectToServer(path);
        if (probe.waitForConnected(350)) {
            probe.disconnectFromServer();
            if (error)
                *error = QStringLiteral("Another Nebula engine is already running (socket %1).").arg(path);
            return false;
        }
        // Stale socket left by a crash or forced termination.
        QLocalServer::removeServer(path);
    }
    m_server = new QLocalServer(this);
    m_server->setSocketOptions(QLocalServer::UserAccessOption);
    if (!m_server->listen(path)) {
        if (error)
            *error = QStringLiteral("Could not open the engine socket %1: %2").arg(path, m_server->errorString());
        delete m_server;
        m_server = nullptr;
        return false;
    }
    if (::chmod(QFile::encodeName(path).constData(), 0600) != 0) {
        // UserAccessOption already restricts access; treat chmod as a warning.
    }
    connect(m_server, &QLocalServer::newConnection, this, &EngineIpcServer::acceptConnections);
    return true;
}

void EngineIpcServer::stop()
{
    if (m_server) {
        m_server->close();
        delete m_server;
        m_server = nullptr;
    }
    QLocalServer::removeServer(engineSocketPath());
}

void EngineIpcServer::acceptConnections()
{
    while (m_server && m_server->hasPendingConnections()) {
        QLocalSocket *socket = m_server->nextPendingConnection();
        if (!socket)
            continue;
        if (!peerIsSameUser(socket)) {
            writeLine(socket, errorReply(QStringLiteral("Engine IPC rejects connections from another user.")));
            socket->disconnectFromServer();
            socket->deleteLater();
            continue;
        }
        socket->setProperty("engineHandshakeDone", false);
        socket->setProperty("engineHandshakeBuffer", QByteArray());
        connect(socket, &QLocalSocket::readyRead, this, [this, socket]() {
            if (!socket->property("engineHandshakeDone").toBool())
                readHandshake(socket);
        });
        connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
    }
}

void EngineIpcServer::readHandshake(QLocalSocket *socket)
{
    QByteArray buffer = socket->property("engineHandshakeBuffer").toByteArray();
    buffer += socket->readAll();
    if (buffer.size() > kMaxHandshakeBytes) {
        writeLine(socket, errorReply(QStringLiteral("Engine handshake is too large.")));
        socket->disconnectFromServer();
        return;
    }
    const int newline = buffer.indexOf('\n');
    if (newline < 0) {
        socket->setProperty("engineHandshakeBuffer", buffer);
        return;
    }
    socket->setProperty("engineHandshakeDone", true);
    const QByteArray line = buffer.left(newline).trimmed();
    const QByteArray remaining = buffer.mid(newline + 1);
    QJsonParseError parse{};
    const QJsonDocument doc = QJsonDocument::fromJson(line, &parse);
    if (parse.error != QJsonParseError::NoError || !doc.isObject()) {
        writeLine(socket, errorReply(QStringLiteral("Engine handshake is not valid JSON.")));
        socket->disconnectFromServer();
        return;
    }
    const QJsonObject hello = doc.object();
    if (hello.value(QStringLiteral("type")).toString() != QLatin1String("hello")
        || hello.value(QStringLiteral("protocol")).toInt() != kProtocolVersion) {
        writeLine(socket, errorReply(QStringLiteral("Unsupported engine IPC protocol. Restart both Nebula and the MCP bridge.")));
        socket->disconnectFromServer();
        return;
    }
    const QString mode = hello.value(QStringLiteral("permissions")).toString(QStringLiteral("controlled")).trimmed().toLower();
    Control::Permission permission = Control::Permission::Controlled;
    if (mode == QLatin1String("read-only") || mode == QLatin1String("readonly") || mode == QLatin1String("read_only"))
        permission = Control::Permission::ReadOnly;
    else if (mode == QLatin1String("controlled"))
        permission = Control::Permission::Controlled;
    else if (mode == QLatin1String("full"))
        permission = Control::Permission::Full;
    else {
        writeLine(socket, errorReply(QStringLiteral("Unknown permission mode '%1'.").arg(mode)));
        socket->disconnectFromServer();
        return;
    }
    if (!m_app) {
        writeLine(socket, errorReply(QStringLiteral("This Nebula process has no application engine.")));
        socket->disconnectFromServer();
        return;
    }

    // Each MCP client gets its own Control session with its own permission
    // mode, but all sessions share the single AppController engine.
    Control *sessionControl = new Control(m_app, socket);
    sessionControl->setPermission(permission);
    sessionControl->setTrusted(hello.value(QStringLiteral("trusted")).toBool());
    sessionControl->setClientInfo(hello.value(QStringLiteral("client")).toString(QStringLiteral("mcp-bridge")),
                                  hello.value(QStringLiteral("client_version")).toString());
    McpServer *server = new McpServer(m_app, sessionControl, socket);
    writeLine(socket, QJsonObject{{QStringLiteral("type"), QStringLiteral("hello")},
                                  {QStringLiteral("ok"), true},
                                  {QStringLiteral("protocol"), kProtocolVersion},
                                  {QStringLiteral("engine_pid"), qint64(::getpid())},
                                  {QStringLiteral("shared_engine"), true},
                                  {QStringLiteral("permissions"), mode}});
    QString error;
    if (!server->startSocket(socket, &error)) {
        writeLine(socket, errorReply(error));
        socket->disconnectFromServer();
        return;
    }
    if (!remaining.trimmed().isEmpty()) {
        // A client may pipeline MCP lines immediately after the handshake.
        const QList<QByteArray> lines = remaining.split('\n');
        for (const QByteArray &raw : lines) {
            const QByteArray line = raw.trimmed();
            if (!line.isEmpty())
                server->processLine(line);
        }
    }
}

EngineClientBridge::EngineClientBridge(QObject *parent)
    : QObject(parent)
    , m_socket(new QLocalSocket(this))
{
}

EngineClientBridge::~EngineClientBridge()
{
    if (m_stdin) {
        m_stdin->setEnabled(false);
        delete m_stdin;
        m_stdin = nullptr;
    }
}

bool EngineClientBridge::attach(const QString &permissions, bool trusted, QString *error)
{
    if (error)
        error->clear();
    m_socket->connectToServer(engineSocketPath());
    if (!m_socket->waitForConnected(700)) {
        if (error)
            *error = QStringLiteral("No running Nebula engine at %1.").arg(engineSocketPath());
        return false;
    }
    QJsonObject hello{{QStringLiteral("type"), QStringLiteral("hello")},
                      {QStringLiteral("protocol"), kProtocolVersion},
                      {QStringLiteral("permissions"), permissions},
                      {QStringLiteral("trusted"), trusted},
                      {QStringLiteral("client"), QStringLiteral("mcp-bridge")},
                      {QStringLiteral("client_version"), QStringLiteral("1.0.0")}};
    m_socket->write(QJsonDocument(hello).toJson(QJsonDocument::Compact) + '\n');
    if (!m_socket->waitForBytesWritten(1000)) {
        if (error)
            *error = QStringLiteral("Could not send the engine handshake.");
        return false;
    }
    QByteArray buffer;
    QElapsedTimer timer;
    timer.start();
    while (!buffer.contains('\n') && timer.elapsed() < 3000) {
        if (m_socket->bytesAvailable() == 0 && !m_socket->waitForReadyRead(200)) {
            if (m_socket->state() != QLocalSocket::ConnectedState)
                break;
            continue;
        }
        buffer += m_socket->readAll();
    }
    const int newline = buffer.indexOf('\n');
    if (newline < 0) {
        if (error)
            *error = QStringLiteral("The Nebula engine did not answer the handshake.");
        return false;
    }
    const QJsonObject reply = QJsonDocument::fromJson(buffer.left(newline)).object();
    if (!reply.value(QStringLiteral("ok")).toBool()) {
        if (error)
            *error = reply.value(QStringLiteral("error")).toString(QStringLiteral("Engine handshake failed."));
        return false;
    }
    qWarning("nebula mcp: attached to shared engine pid %lld",
             static_cast<long long>(reply.value(QStringLiteral("engine_pid")).toInteger()));
    m_attached = true;
    return true;
}

void EngineClientBridge::start()
{
    connect(m_socket, &QLocalSocket::readyRead, this, &EngineClientBridge::readEngine);
    connect(m_socket, &QLocalSocket::disconnected, this, [this]() {
        m_attached = false;
        if (m_stdin) {
            m_stdin->setEnabled(false);
        }
        QCoreApplication::exit(1);
    });
    m_stdin = new QSocketNotifier(STDIN_FILENO, QSocketNotifier::Read, this);
    connect(m_stdin, &QSocketNotifier::activated, this, &EngineClientBridge::readStdin);
    if (m_socket->bytesAvailable() > 0)
        readEngine();
}

void EngineClientBridge::writeStdout(const QByteArray &data)
{
    const char *p = data.constData();
    qsizetype left = data.size();
    while (left > 0) {
        const ssize_t n = ::write(STDOUT_FILENO, p, size_t(left));
        if (n <= 0)
            return;
        p += n;
        left -= n;
    }
}

void EngineClientBridge::readEngine()
{
    const QByteArray data = m_socket->readAll();
    if (!data.isEmpty())
        writeStdout(data);
}

void EngineClientBridge::readStdin()
{
    if (m_stdinClosed)
        return;
    char buf[65536];
    const ssize_t n = ::read(STDIN_FILENO, buf, sizeof buf);
    if (n <= 0) {
        m_stdinClosed = true;
        if (m_stdin)
            m_stdin->setEnabled(false);
        m_socket->flush();
        m_socket->disconnectFromServer();
        // The engine and any active recording/stream keep running.
        QCoreApplication::exit(0);
        return;
    }
    if (m_socket->state() == QLocalSocket::ConnectedState) {
        m_socket->write(buf, int(n));
        m_socket->flush();
    }
}

} // namespace nb
