// SPDX-License-Identifier: GPL-3.0-or-later
// Local engine IPC: one GUI or headless owner hosts the shared AppController
// and Control sessions; additional `nebula mcp` processes attach as MCP STDIO
// bridges instead of creating a second engine.
#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

class QLocalServer;
class QLocalSocket;
class QSocketNotifier;

namespace nb {

class AppController;

QString engineSocketPath();
bool engineIsRunning();
// Returns true when an engine is reachable. If false, `alreadyRunning` tells
// whether a live socket was found but the handshake failed.
bool probeEngine(bool *alreadyRunning, QString *error = nullptr);

class EngineIpcServer : public QObject {
    Q_OBJECT
public:
    explicit EngineIpcServer(AppController *app, QObject *parent = nullptr);
    ~EngineIpcServer() override;

    bool start(QString *error);
    void stop();
    bool running() const;

private:
    void acceptConnections();
    void readHandshake(QLocalSocket *socket);

    AppController *m_app = nullptr;
    QLocalServer *m_server = nullptr;
};

// STDIO MCP client that forwards to the running engine over the local socket.
class EngineClientBridge : public QObject {
    Q_OBJECT
public:
    explicit EngineClientBridge(QObject *parent = nullptr);
    ~EngineClientBridge() override;

    bool attach(const QString &permissions, bool trusted, QString *error);
    void start();
    bool attached() const { return m_attached; }

private:
    void readStdin();
    void readEngine();
    void writeStdout(const QByteArray &data);

    QLocalSocket *m_socket = nullptr;
    QSocketNotifier *m_stdin = nullptr;
    bool m_attached = false;
    bool m_stdinClosed = false;
};

} // namespace nb
