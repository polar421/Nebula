// SPDX-License-Identifier: GPL-3.0-or-later
#include "overlay/OverlayIpc.h"

#include "app/AppController.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPointer>
#include <QStandardPaths>

#include <unistd.h>

namespace nb {
namespace {

constexpr int kMaxRequestBytes = 64 * 1024;

QJsonObject reply(bool ok, const QJsonObject &result, const QString &error)
{
    QJsonObject o;
    o.insert(QStringLiteral("ok"), ok);
    if (ok)
        o.insert(QStringLiteral("result"), result);
    else
        o.insert(QStringLiteral("error"), error);
    return o;
}

} // namespace

QString overlaySocketPath()
{
    QString runtime = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (runtime.isEmpty())
        runtime = QDir::tempPath();
    return QDir(runtime).filePath(QStringLiteral("nebula-overlay-%1.sock").arg(::geteuid()));
}

QJsonObject overlayCall(const QString &method, const QJsonObject &params, QString *error,
                        int timeoutMs)
{
    if (error)
        error->clear();

    QLocalSocket socket;
    socket.connectToServer(overlaySocketPath());
    if (!socket.waitForConnected(500)) {
        if (error)
            *error = QStringLiteral("The Nebula desktop app is not running. Start it to use the overlay.");
        return {};
    }

    QJsonObject request;
    request.insert(QStringLiteral("method"), method);
    request.insert(QStringLiteral("params"), params);
    socket.write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
    if (!socket.waitForBytesWritten(500)) {
        if (error)
            *error = QStringLiteral("Could not send the overlay request to the desktop app.");
        return {};
    }

    QByteArray buffer;
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs) {
        if (socket.bytesAvailable() <= 0 && !socket.waitForReadyRead(250)) {
            if (socket.state() != QLocalSocket::ConnectedState)
                break;
            continue;
        }
        buffer += socket.readAll();
        const int newline = buffer.indexOf('\n');
        if (newline < 0) {
            if (buffer.size() > kMaxRequestBytes)
                break;
            continue;
        }
        const QJsonObject response = QJsonDocument::fromJson(buffer.left(newline)).object();
        if (!response.value(QStringLiteral("ok")).toBool()) {
            if (error)
                *error = response.value(QStringLiteral("error")).toString(
                    QStringLiteral("The overlay request failed."));
            return {};
        }
        return response.value(QStringLiteral("result")).toObject();
    }

    if (error)
        *error = QStringLiteral("The Nebula desktop app did not answer the overlay request.");
    return {};
}

OverlayIpcServer::OverlayIpcServer(AppController *app, QObject *parent)
    : QObject(parent)
    , m_app(app)
{
}

OverlayIpcServer::~OverlayIpcServer()
{
    if (m_server) {
        m_server->close();
        QLocalServer::removeServer(overlaySocketPath());
    }
}

bool OverlayIpcServer::start(QString *error)
{
    if (m_server)
        return true;
    const QString path = overlaySocketPath();
    // Do not remove a live socket and steal the bridge from another instance.
    if (QFile::exists(path)) {
        QLocalSocket probe;
        probe.connectToServer(path);
        if (probe.waitForConnected(200)) {
            probe.disconnectFromServer();
            if (error)
                *error = QStringLiteral("Another Nebula desktop instance already owns %1.").arg(path);
            return false;
        }
        QLocalServer::removeServer(path);
    }
    m_server = new QLocalServer(this);
    m_server->setSocketOptions(QLocalServer::UserAccessOption);
    if (!m_server->listen(path)) {
        if (error)
            *error = QStringLiteral("Could not open %1: %2").arg(path, m_server->errorString());
        delete m_server;
        m_server = nullptr;
        return false;
    }
    connect(m_server, &QLocalServer::newConnection, this, [this]() { acceptConnection(); });
    return true;
}

void OverlayIpcServer::acceptConnection()
{
    while (m_server && m_server->hasPendingConnections()) {
        QLocalSocket *socket = m_server->nextPendingConnection();
        if (!socket)
            continue;
        connect(socket, &QLocalSocket::readyRead, this, [this, socket]() { readRequest(socket); });
        connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
    }
}

void OverlayIpcServer::readRequest(QLocalSocket *socket)
{
    QByteArray buffer = socket->property("requestBuffer").toByteArray();
    buffer += socket->readAll();
    if (buffer.size() > kMaxRequestBytes) {
        socket->write(QJsonDocument(reply(false, {}, QStringLiteral("Overlay request is too large.")))
                          .toJson(QJsonDocument::Compact) + '\n');
        socket->flush();
        socket->disconnectFromServer();
        return;
    }
    const int newline = buffer.indexOf('\n');
    if (newline < 0) {
        socket->setProperty("requestBuffer", buffer);
        return;
    }
    socket->setProperty("requestBuffer", QByteArray());
    const QJsonObject request = QJsonDocument::fromJson(buffer.left(newline)).object();
    const QString method = request.value(QStringLiteral("method")).toString();
    const QJsonObject params = request.value(QStringLiteral("params")).toObject();
    if (method == QLatin1String("approve_recording_action")) {
        const QString action = params.value(QStringLiteral("action")).toString();
        const QString detail = params.value(QStringLiteral("detail")).toString(
            QStringLiteral("Allow this sensitive recording operation?"));
        QPointer<QLocalSocket> guard(socket);
        m_app->requestUserApproval(action, detail, [guard](bool approved) {
            if (!guard)
                return;
            QJsonObject result;
            result.insert(QStringLiteral("approved"), approved);
            const QJsonObject response = reply(true, result, {});
            guard->write(QJsonDocument(response).toJson(QJsonDocument::Compact) + '\n');
            guard->flush();
            guard->disconnectFromServer();
        });
        return;
    }
    QString error;
    const QJsonObject result = m_app->handleOverlayRpc(method, params, &error);
    const QJsonObject response = error.isEmpty() ? reply(true, result, {}) : reply(false, {}, error);
    socket->write(QJsonDocument(response).toJson(QJsonDocument::Compact) + '\n');
    socket->flush();
    socket->disconnectFromServer();
}

} // namespace nb
