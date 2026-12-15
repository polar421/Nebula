// SPDX-License-Identifier: GPL-3.0-or-later
// Global shortcuts for the overlay and the recording actions. KDE uses
// KGlobalAccel; other desktops report that the backend is unavailable instead of
// falling back to an X11-only key grab.
#pragma once

#include "config/Config.h"

#include <QHash>
#include <QObject>
#include <QString>

class QAction;

namespace nb {

class GlobalShortcuts : public QObject {
    Q_OBJECT
public:
    explicit GlobalShortcuts(QObject *parent = nullptr);
    ~GlobalShortcuts() override;

    bool init(QString *error);
    bool available() const { return m_available; }
    QString backend() const { return m_backend; }

    static QStringList ids();
    static QString label(const QString &id);
    static QString defaultFor(const QString &id);

    QString get(const QString &id) const;
    // Checks a complete set of sequences without registering anything. Used to
    // validate a multi-field settings change before the first value is applied.
    bool validate(const QHash<QString, QString> &values, QString *error) const;
    bool set(const QString &id, const QString &sequence, QString *error);
    bool reset(const QString &id, QString *error);
    bool apply(const OverlaySettings &settings, QString *error);

    // Returns the other application that owns this sequence, or an empty string.
    QString conflictFor(const QString &sequence, const QString &ignoreId = {}) const;

signals:
    void activated(const QString &id);

private:
    QAction *action(const QString &id) const;

    QHash<QString, QAction *> m_actions;
    // The sequence currently registered in KGlobalAccel for each action. QAction
    // itself does not report the KGlobalAccel binding, so it is tracked here.
    QHash<QString, QString> m_seqs;
    bool m_available = false;
    QString m_backend = QStringLiteral("Unavailable");
};

} // namespace nb
