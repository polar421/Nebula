// SPDX-License-Identifier: GPL-3.0-or-later
// Model Context Protocol server. Framing and lifecycle live here; every tool,
// resource and prompt is handled by the shared Control layer.
#pragma once

#include "control/Control.h"

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QObject>
#include <QSet>
#include <QStringList>

class QLocalSocket;
class QSocketNotifier;
class QTimer;

namespace nb {

class AppController;

class McpServer : public QObject {
    Q_OBJECT
public:
    McpServer(AppController *app, Control *control, QObject *parent = nullptr);
    ~McpServer() override;

    bool start(QString *error);
    // Runs this MCP session over a local engine socket instead of stdio.
    bool startSocket(QLocalSocket *socket, QString *error);
    void stop();
    bool running() const { return m_running; }

    // Used by the test client and by notification code.
    void processLine(const QByteArray &line);

signals:
    void actionLogged(const QString &client, const QString &tool, bool ok);
    void clientClosed();

private:
    void readStdin();
    void readSocket();
    void processBuffer();
    bool knownResource(const QString &uri) const;
    void send(const QJsonObject &message);
    void sendResult(const QJsonValue &id, const QJsonObject &result);
    void sendError(const QJsonValue &id, int code, const QString &message,
                   const QJsonObject &data = {});
    void handle(const QJsonObject &request);
    void handleInitialize(const QJsonValue &id, const QJsonObject &params);
    void handleToolsCall(const QJsonValue &id, const QJsonObject &params);
    void handleResourceRead(const QJsonValue &id, const QJsonObject &params);
    void handlePromptGet(const QJsonValue &id, const QJsonObject &params);
    QJsonObject capabilities() const;
    QJsonObject resourceList() const;
    QJsonObject promptList() const;
    QJsonArray actionList() const;
    QJsonArray clientList() const;
    void logAction(const QString &tool, bool ok, const QString &code,
                   const QJsonObject &arguments);
    void notifyMessage(const QString &level, const QString &text);
    QJsonObject annotationsFor(const Control::Tool &tool) const;
    static QJsonObject redactArgs(QJsonObject args);

    AppController *m_app = nullptr;
    Control *m_control = nullptr;
    QSocketNotifier *m_stdin = nullptr;
    QLocalSocket *m_socket = nullptr;
    QTimer *m_notifyTimer = nullptr;
    QSet<QString> m_pendingTopics;
    QByteArray m_buffer;
    bool m_running = false;
    bool m_initialized = false;
    QString m_protocolVersion;
    QString m_logLevel = QStringLiteral("info");
    QString m_clientName;
    QString m_clientVersion;
    QSet<QString> m_subscriptions;
    QJsonArray m_actions;
    QJsonArray m_clients;
};

} // namespace nb
