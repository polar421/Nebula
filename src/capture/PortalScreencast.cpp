// SPDX-License-Identifier: GPL-3.0-or-later
#include "capture/PortalScreencast.h"

#include "core/Core.h"

#include <QDBusAbstractInterface>
#include <QDBusArgument>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusUnixFileDescriptor>
#include <QTimer>
#include <QUuid>

#include <unistd.h>

namespace nb {
namespace {

constexpr const char *kService = "org.freedesktop.portal.Desktop";
constexpr const char *kPath = "/org/freedesktop/portal/desktop";
constexpr const char *kScreenCast = "org.freedesktop.portal.ScreenCast";
constexpr const char *kRequest = "org.freedesktop.portal.Request";
constexpr const char *kSession = "org.freedesktop.portal.Session";

// The start call may wait for the user to pick a screen or window.
constexpr int kPickerTimeoutMs = 5 * 60 * 1000;
constexpr int kCallTimeoutMs = 20 * 1000;

} // namespace

// A request object from the portal. Declaring the signal lets QDBusAbstractInterface
// subscribe to the remote Response signal; the object path identifies the request.
class PortalRequest : public QDBusAbstractInterface {
    Q_OBJECT
public:
    explicit PortalRequest(const QString &objectPath, QObject *parent = nullptr)
        : QDBusAbstractInterface(QStringLiteral("org.freedesktop.portal.Desktop"), objectPath,
                                 "org.freedesktop.portal.Request",
                                 QDBusConnection::sessionBus(), parent)
    {
    }

signals:
    void Response(uint response, const QVariantMap &results);
};

PortalScreencast::PortalScreencast(QObject *parent)
    : QObject(parent)
    , m_bus(QDBusConnection::sessionBus())
{
}

PortalScreencast::~PortalScreencast()
{
    closeSession();
}

bool PortalScreencast::available() const
{
    return m_bus.isConnected()
           && m_bus.interface()->isServiceRegistered(QString::fromLatin1(kService));
}

void PortalScreencast::subscribe(const QString &path)
{
    if (m_requests.contains(path))
        return;
    auto *request = new PortalRequest(path, this);
    connect(request, &PortalRequest::Response, this,
            [this, path](uint response, const QVariantMap &results) {
                dispatch(path, response, results);
            });
    m_requests.insert(path, request);
}

void PortalScreencast::dispatch(const QString &path, uint response, const QVariantMap &results)
{
    auto it = m_pending.find(path);
    if (it == m_pending.end())
        return;
    Handler handler = it.value();
    m_pending.erase(it);
    if (auto *timer = m_timers.take(path)) {
        timer->stop();
        timer->deleteLater();
    }
    if (auto *request = m_requests.take(path))
        request->deleteLater();
    if (handler)
        handler(response, results);
}

QString PortalScreencast::predictRequestPath(const QString &token) const
{
    QString sender = m_bus.baseService().mid(1);
    sender.replace(QLatin1Char('.'), QLatin1Char('_'));
    return QStringLiteral("/org/freedesktop/portal/desktop/request/%1/%2").arg(sender, token);
}

void PortalScreencast::request(const QString &interface, const QString &method,
                               const QVariantList &args, const QVariantMap &options,
                               Handler handler, int timeoutMs)
{
    const QString token = QStringLiteral("nebula_") + QUuid::createUuid().toString(QUuid::Id128).left(12);
    const QString predicted = predictRequestPath(token);

    QVariantMap opts = options;
    opts.insert(QStringLiteral("handle_token"), token);

    m_pending.insert(predicted, handler);
    subscribe(predicted);
    auto *timer = new QTimer(this);
    timer->setSingleShot(true);
    timer->setInterval(timeoutMs);
    connect(timer, &QTimer::timeout, this, [this, predicted]() {
        auto it = m_pending.find(predicted);
        if (it == m_pending.end())
            return;
        m_pending.erase(it);
        fail(QStringLiteral("The screen capture portal did not respond. "
                            "Check that xdg-desktop-portal-kde is running."));
    });
    m_timers.insert(predicted, timer);
    timer->start();

    QDBusMessage msg = QDBusMessage::createMethodCall(QString::fromLatin1(kService),
                                                      QString::fromLatin1(kPath), interface, method);
    QVariantList fullArgs = args;
    fullArgs.append(opts);
    msg.setArguments(fullArgs);

    QDBusPendingCall call = m_bus.asyncCall(msg);
    auto *watcher = new QDBusPendingCallWatcher(call, this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, predicted, watcher](QDBusPendingCallWatcher *w) {
                QDBusPendingReply<QDBusObjectPath> reply = *w;
                if (reply.isError()) {
                    auto it = m_pending.find(predicted);
                    if (it != m_pending.end()) {
                        m_pending.erase(it);
                        if (auto *t = m_timers.take(predicted)) {
                            t->stop();
                            t->deleteLater();
                        }
                    }
                    fail(QStringLiteral("Portal call failed: %1").arg(reply.error().message()));
                    return;
                }
                // Some portals return a different request path; move the handler.
                const QString actual = reply.value().path();
                if (!actual.isEmpty() && actual != predicted) {
                    auto it = m_pending.find(predicted);
                    if (it != m_pending.end()) {
                        Handler h = it.value();
                        m_pending.erase(it);
                        m_pending.insert(actual, h);
                        subscribe(actual);
                        if (auto *t = m_timers.take(predicted)) {
                            m_timers.insert(actual, t);
                        }
                    }
                }
                w->deleteLater();
            });
}

void PortalScreencast::start(uint typeFlags, bool cursor, const QString &restoreToken)
{
    if (!available()) {
        fail(QStringLiteral("org.freedesktop.portal.Desktop is not available. "
                            "Install and start xdg-desktop-portal and xdg-desktop-portal-kde."));
        return;
    }
    closeSession();
    m_pending.clear();
    for (QTimer *t : std::as_const(m_timers)) {
        t->stop();
        t->deleteLater();
    }
    m_timers.clear();
    m_types = typeFlags;
    m_cursor = cursor;
    m_restoreToken = restoreToken;
    m_finishing = false;

    QVariantMap opts;
    opts.insert(QStringLiteral("session_handle_token"),
                QStringLiteral("nebula_") + QUuid::createUuid().toString(QUuid::Id128).left(8));
    request(QString::fromLatin1(kScreenCast), QStringLiteral("CreateSession"), {}, opts,
            [this](uint r, const QVariantMap &res) { onCreateSession(r, res); }, kCallTimeoutMs);
}

void PortalScreencast::onCreateSession(uint response, const QVariantMap &results)
{
    if (response != 0) {
        fail(QStringLiteral("The portal refused to create a screen capture session."));
        return;
    }
    m_sessionPath = results.value(QStringLiteral("session_handle")).toString();
    if (m_sessionPath.isEmpty()) {
        fail(QStringLiteral("The portal did not return a session handle."));
        return;
    }
    if (!m_sessionPath.startsWith(QLatin1Char('/')))
        m_sessionPath = QStringLiteral("/org/freedesktop/portal/desktop/session/") +
                        m_bus.baseService().mid(1).replace(QLatin1Char('.'), QLatin1Char('_')) +
                        QLatin1Char('/') + m_sessionPath;

    QVariantMap opts;
    opts.insert(QStringLiteral("types"), uint(m_types));
    opts.insert(QStringLiteral("multiple"), false);
    opts.insert(QStringLiteral("cursor_mode"), cursorModeOption(m_cursor));
    opts.insert(QStringLiteral("persist_mode"), uint(2)); // persist across restarts
    if (!m_restoreToken.isEmpty())
        opts.insert(QStringLiteral("restore_token"), m_restoreToken);

    request(QString::fromLatin1(kScreenCast), QStringLiteral("SelectSources"),
            {QVariant::fromValue(QDBusObjectPath(m_sessionPath))}, opts,
            [this](uint r, const QVariantMap &res) { onSelectSources(r, res); }, kPickerTimeoutMs);
}

void PortalScreencast::onSelectSources(uint response, const QVariantMap &results)
{
    Q_UNUSED(results);
    if (response != 0) {
        fail(response == 1 ? QStringLiteral("Screen capture was cancelled.")
                           : QStringLiteral("The portal rejected the capture selection."));
        return;
    }
    request(QString::fromLatin1(kScreenCast), QStringLiteral("Start"),
            {QVariant::fromValue(QDBusObjectPath(m_sessionPath)), QString()},
            QVariantMap{},
            [this](uint r, const QVariantMap &res) { onStart(r, res); }, kPickerTimeoutMs);
}

void PortalScreencast::onStart(uint response, const QVariantMap &results)
{
    if (response != 0) {
        fail(response == 1 ? QStringLiteral("Screen capture was cancelled.")
                           : QStringLiteral("The portal could not start the capture."));
        return;
    }

    QList<Stream> streams;
    const QDBusArgument arg = results.value(QStringLiteral("streams")).value<QDBusArgument>();
    // The variant may also arrive as a plain list on some portal builds.
    if (arg.currentType() == QDBusArgument::ArrayType) {
        arg.beginArray();
        while (!arg.atEnd()) {
            arg.beginStructure();
            uint nodeId = 0;
            QVariantMap props;
            arg >> nodeId >> props;
            arg.endStructure();
            Stream s;
            s.nodeId = nodeId;
            s.sourceType = props.value(QStringLiteral("source_type")).toUInt();
            s.mappingId = props.value(QStringLiteral("mapping_id")).toUInt();
            s.pipewireSerial = props.value(QStringLiteral("pipewire-serial")).toULongLong();
            streams.append(s);
        }
        arg.endArray();
    }

    if (streams.isEmpty()) {
        fail(QStringLiteral("The portal returned no capture stream."));
        return;
    }

    const QString restore = results.value(QStringLiteral("restore_token")).toString();

    // Pass a duplicate of the portal's PipeWire remote to the capture code.
    QDBusMessage msg = QDBusMessage::createMethodCall(
        QString::fromLatin1(kService), QString::fromLatin1(kPath), QString::fromLatin1(kScreenCast),
        QStringLiteral("OpenPipeWireRemote"));
    msg.setArguments({QVariant::fromValue(QDBusObjectPath(m_sessionPath)), QVariantMap{}});
    QDBusPendingReply<QDBusUnixFileDescriptor> reply = m_bus.call(msg, QDBus::Block, 5000);
    int fd = -1;
    if (!reply.isError() && reply.value().isValid())
        fd = ::dup(reply.value().fileDescriptor());
    else
        logWarn(QStringLiteral("portal"), QStringLiteral("OpenPipeWireRemote failed: %1")
                    .arg(reply.isError() ? reply.error().message() : QStringLiteral("no fd")));

    m_finishing = true;
    logInfo(QStringLiteral("portal"),
            QStringLiteral("capture ready: %1 stream(s), node %2")
                .arg(streams.size())
                .arg(streams.first().nodeId));
    emit ready(streams, fd, restore);
}

void PortalScreencast::cancel()
{
    m_pending.clear();
    for (QTimer *t : std::as_const(m_timers)) {
        t->stop();
        t->deleteLater();
    }
    m_timers.clear();
    closeSession();
}

void PortalScreencast::closeSession()
{
    if (m_sessionPath.isEmpty())
        return;
    QDBusMessage msg = QDBusMessage::createMethodCall(QString::fromLatin1(kService),
                                                      m_sessionPath, QString::fromLatin1(kSession),
                                                      QStringLiteral("Close"));
    m_bus.send(msg);
    m_sessionPath.clear();
}

void PortalScreencast::fail(const QString &message)
{
    for (QTimer *t : std::as_const(m_timers)) {
        t->stop();
        t->deleteLater();
    }
    m_timers.clear();
    m_pending.clear();
    closeSession();
    logError(QStringLiteral("portal"), message);
    emit failed(message);
}

} // namespace nb

#include "PortalScreencast.moc"
