// SPDX-License-Identifier: GPL-3.0-or-later
// XDG Desktop Portal ScreenCast client.
//
// Flow (portal spec >= 4):
//   CreateSession -> SelectSources(types, multiple, cursor_mode, restore_token)
//   -> Start -> streams + restore_token, then OpenPipeWireRemote for an fd.
//
// KWin (KDE Plasma 6) implements this interface, including window capture and
// restore tokens. The picker dialog is shown by the system, not by Nebula.
#pragma once

#include <QDBusConnection>
#include <QList>
#include <QObject>
#include <QVariantMap>

#include <functional>

class QTimer;

namespace nb {

class PortalScreencast : public QObject {
    Q_OBJECT
public:
    struct Stream {
        uint nodeId = 0;
        uint sourceType = 0;
        uint mappingId = 0;
        quint64 pipewireSerial = 0;
    };

    explicit PortalScreencast(QObject *parent = nullptr);
    ~PortalScreencast() override;

    bool available() const;

    // typeFlags: 1 = monitors, 2 = windows, 4 = virtual.
    void start(uint typeFlags, bool cursor, const QString &restoreToken);
    // Portal SelectSources cursor_mode: 1 = hidden, 2 = embedded in frames.
    static unsigned cursorModeOption(bool cursor) { return cursor ? 2u : 1u; }
    void cancel();
    bool busy() const { return !m_pending.isEmpty(); }
    QString sessionPath() const { return m_sessionPath; }

signals:
    void ready(const QList<nb::PortalScreencast::Stream> &streams, int pipewireFd,
               const QString &restoreToken);
    void failed(const QString &message);

private:
    using Handler = std::function<void(uint response, const QVariantMap &results)>;

    void subscribe(const QString &path);
    void dispatch(const QString &path, uint response, const QVariantMap &results);
    void request(const QString &interface, const QString &method,
                 const QVariantList &args, const QVariantMap &options, Handler handler,
                 int timeoutMs);
    void onCreateSession(uint response, const QVariantMap &results);
    void onSelectSources(uint response, const QVariantMap &results);
    void onStart(uint response, const QVariantMap &results);
    void closeSession();
    QString predictRequestPath(const QString &token) const;
    void fail(const QString &message);

    QDBusConnection m_bus;
    QHash<QString, Handler> m_pending;
    QHash<QString, QTimer *> m_timers;
    QHash<QString, QObject *> m_requests;
    QString m_sessionPath;
    QString m_restoreToken;
    uint m_types = 1;
    bool m_cursor = true;
    bool m_finishing = false;
};

} // namespace nb
Q_DECLARE_METATYPE(nb::PortalScreencast::Stream)
