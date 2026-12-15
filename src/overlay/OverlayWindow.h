// SPDX-License-Identifier: GPL-3.0-or-later
// The desktop overlay window. QML owns the look; this object owns the window,
// the layer-shell surface and the show/hide animation timing.
#pragma once

#include "config/Config.h"

#include <QImage>
#include <QObject>
#include <QPointer>
#include <QString>

class QQmlEngine;
class QQuickView;
class QScreen;
class QWindow;
class QTimer;

namespace nb {

class AppController;
class OverlayWindow;

} // namespace nb

namespace nb {

class OverlayWindow : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool open READ open WRITE setOpen NOTIFY openChanged)
    Q_PROPERTY(bool testMode READ testMode WRITE setTestMode NOTIFY testModeChanged)
    Q_PROPERTY(bool layerShell READ layerShellActive CONSTANT)
    Q_PROPERTY(QString backend READ backend CONSTANT)

public:
    OverlayWindow(AppController *app, QQmlEngine *engine, QObject *parent = nullptr);
    ~OverlayWindow() override;

    bool showOverlay(QString *error = nullptr);
    void hideOverlay();
    bool isShown() const { return m_shown; }
    bool open() const { return m_open; }
    void setOpen(bool value);
    bool testMode() const { return m_testMode; }
    void setTestMode(bool value);
    bool layerShellActive() const { return m_layerShell; }
    QWindow *window() const;
    QString backend() const;
    QImage grab() const;

    QString screenName() const;
    bool hideFromCaptureSupported() const;
    QString hideFromCaptureStatus() const;

    Q_INVOKABLE void hideNow();
    bool refreshScreen();

signals:
    void openChanged();
    void testModeChanged();
    void shownChanged(bool shown);

private:
    QScreen *selectScreen(QString *error = nullptr);
    void applyBackend(QScreen *screen);

    AppController *m_app = nullptr;
    QQuickView *m_window = nullptr;
    QTimer *m_hideTimer = nullptr;
    bool m_open = false;
    bool m_shown = false;
    bool m_testMode = false;
    bool m_layerShell = false;
    QString m_screenName;
};

} // namespace nb
