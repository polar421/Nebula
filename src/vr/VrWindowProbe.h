// SPDX-License-Identifier: GPL-3.0-or-later
// Enumerates desktop windows through KWin's supported scripting API and reports
// them to Nebula over the session bus. This only reads window metadata; it does
// not control KWin, the portal or the VR runtime.
#pragma once

#include <QObject>
#include <QString>
#include <QVector>

namespace nb {

struct VrWindowInfo {
    QString id;
    QString caption;
    QString resourceClass;
    int pid = 0;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    bool minimized = false;
    bool keepAbove = false;
    bool skipTaskbar = false;
    bool vrCandidate = false;
    bool mirrorCandidate = false;
    QString appName;
};

class VrWindowProbe : public QObject {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "io.github.nebula.VRWindowProbe")
public:
    explicit VrWindowProbe(QObject *parent = nullptr);
    ~VrWindowProbe() override;

    static bool supported();
    bool available() const { return m_registered; }
    bool request();
    QVector<VrWindowInfo> windows() const { return m_windows; }
    quint64 generation() const { return m_generation; }
    QString lastError() const { return m_lastError; }
    void cleanup();

public slots:
    void reportWindows(const QString &json);

signals:
    void windowsUpdated();

private:
    bool ensureRegistered();
    QString scriptPath() const;

    bool m_registered = false;
    QString m_service;
    QString m_plugin = QStringLiteral("nebula-vr-window-probe");
    QVector<VrWindowInfo> m_windows;
    quint64 m_generation = 0;
    QString m_lastError;
};

} // namespace nb
