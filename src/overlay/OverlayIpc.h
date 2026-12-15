// SPDX-License-Identifier: GPL-3.0-or-later
// Local bridge between the headless MCP process and the desktop GUI. The MCP
// server talks to the same AppController that owns the overlay, so there is
// only one overlay implementation and one settings file.
#pragma once

#include <QJsonObject>
#include <QObject>
#include <QString>

class QLocalServer;
class QLocalSocket;

namespace nb {

class AppController;

QString overlaySocketPath();

// Sends one request to a running desktop app. Blocking with a short timeout;
// the MCP request handling path is synchronous already.
QJsonObject overlayCall(const QString &method, const QJsonObject &params = {},
                        QString *error = nullptr, int timeoutMs = 1800);

class OverlayIpcServer : public QObject {
    Q_OBJECT
public:
    explicit OverlayIpcServer(AppController *app, QObject *parent = nullptr);
    ~OverlayIpcServer() override;

    bool start(QString *error);

private:
    void acceptConnection();
    void readRequest(QLocalSocket *socket);

    AppController *m_app = nullptr;
    QLocalServer *m_server = nullptr;
};

} // namespace nb
