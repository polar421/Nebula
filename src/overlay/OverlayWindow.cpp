// SPDX-License-Identifier: GPL-3.0-or-later
#include "overlay/OverlayWindow.h"

#include "app/AppController.h"
#include "core/Core.h"
#include "overlay/KWinCaptureRule.h"

#include <QGuiApplication>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickView>
#include <QScreen>
#include <QTimer>

#ifdef NEBULA_HAVE_LAYERSHELLQT
#include <LayerShellQt/Window>
#endif

namespace nb {
namespace {

bool kdeWayland()
{
    const QString desktop = qEnvironmentVariable("XDG_CURRENT_DESKTOP");
    return QGuiApplication::platformName().startsWith(QStringLiteral("wayland"))
           && (desktop.contains(QStringLiteral("KDE"), Qt::CaseInsensitive)
               || qEnvironmentVariableIsSet("KDE_FULL_SESSION"));
}

} // namespace

OverlayWindow::OverlayWindow(AppController *app, QQmlEngine *engine, QObject *parent)
    : QObject(parent)
    , m_app(app)
    , m_hideTimer(new QTimer(this))
{
    m_hideTimer->setSingleShot(true);
    m_hideTimer->setInterval(90);
    connect(m_hideTimer, &QTimer::timeout, this, [this]() {
        if (m_window)
            m_window->hide();
        m_shown = false;
        emit shownChanged(false);
    });

    if (!engine) {
        qWarning("Overlay window has no QML engine.");
        return;
    }

    engine->rootContext()->setContextProperty(QStringLiteral("OverlayApi"), this);
    m_window = new QQuickView(engine, nullptr);
    m_window->setTitle(QStringLiteral("Nebula Overlay"));
    m_window->setColor(Qt::transparent);
    m_window->setResizeMode(QQuickView::SizeRootObjectToView);
    m_window->setSource(QUrl(QStringLiteral("qrc:/qt/qml/Nebula/Overlay.qml")));
    if (m_window->status() != QQuickView::Ready)
        qWarning() << "Could not create the overlay window:" << m_window->status() << m_window->errors();
    qInfo("[ overlay ] QML status %d, root %p", int(m_window->status()),
          static_cast<void *>(m_window->rootObject()));

#ifdef NEBULA_HAVE_LAYERSHELLQT
    m_layerShell = kdeWayland() && !qEnvironmentVariableIsSet("NEBULA_OVERLAY_TOPLEVEL");
#else
    m_layerShell = false;
#endif

    QString reason;
    QScreen *screen = m_app->overlayTargetScreen(&reason);
    if (!screen)
        screen = QGuiApplication::primaryScreen();
    if (screen) {
        m_window->setScreen(screen);
        m_screenName = screen->name();
    }
    applyBackend(screen);
}

OverlayWindow::~OverlayWindow()
{
    if (m_window)
        delete m_window;
}

QString OverlayWindow::backend() const
{
    if (m_layerShell)
        return QStringLiteral("LayerShellQt (KDE Wayland)");
    if (QGuiApplication::platformName().startsWith(QStringLiteral("wayland")))
        return QStringLiteral("Wayland toplevel (no layer shell)");
    if (!QGuiApplication::platformName().isEmpty())
        return QStringLiteral("%1 toplevel").arg(QGuiApplication::platformName());
    return QStringLiteral("Unavailable");
}

QWindow *OverlayWindow::window() const
{
    return m_window;
}

QImage OverlayWindow::grab() const
{
    return m_window ? m_window->grabWindow() : QImage();
}

QString OverlayWindow::screenName() const
{
    return m_screenName;
}

bool OverlayWindow::hideFromCaptureSupported() const
{
    return KWinCaptureRule::supported();
}

QString OverlayWindow::hideFromCaptureStatus() const
{
    return KWinCaptureRule::statusText(m_app->appSettings().overlay.hideFromCapture);
}

void OverlayWindow::applyBackend(QScreen *screen)
{
    if (!m_window)
        return;
#ifdef NEBULA_HAVE_LAYERSHELLQT
    if (m_layerShell) {
        auto *lw = LayerShellQt::Window::get(m_window);
        LayerShellQt::Window::Anchors anchors = LayerShellQt::Window::AnchorTop;
        anchors |= LayerShellQt::Window::AnchorBottom;
        anchors |= LayerShellQt::Window::AnchorLeft;
        anchors |= LayerShellQt::Window::AnchorRight;
        lw->setAnchors(anchors);
        lw->setLayer(LayerShellQt::Window::LayerOverlay);
        lw->setExclusiveZone(0);
        lw->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityExclusive);
        lw->setActivateOnShow(true);
        lw->setScope(QStringLiteral("nebula-overlay"));
        lw->setCloseOnDismissed(false);
        if (screen)
            lw->setScreen(screen);
        return;
    }
#endif
    m_window->setFlags(Qt::FramelessWindowHint | Qt::Tool | Qt::WindowStaysOnTopHint);
    if (screen)
        m_window->setGeometry(screen->geometry());
}

QScreen *OverlayWindow::selectScreen(QString *error)
{
    QString reason;
    QScreen *screen = m_app->overlayTargetScreen(&reason);
    if (!screen) {
        if (error)
            *error = reason.isEmpty() ? QStringLiteral("The selected display is not available.")
                                      : reason;
        return nullptr;
    }
    const QRect available = screen->availableGeometry();
    m_screenName = screen->name();
    if (m_window) {
        m_window->setScreen(screen);
        m_window->resize(available.size());
        qInfo("[ overlay ] target %s dpr=%.2f window-dpr=%.2f available=%dx%d",
              qPrintable(screen->name()), screen->devicePixelRatio(),
              m_window->devicePixelRatio(), available.width(), available.height());
    }
#ifdef NEBULA_HAVE_LAYERSHELLQT
    if (m_layerShell) {
        auto *lw = LayerShellQt::Window::get(m_window);
        const QRect geometry = screen->geometry();
        // Keep the surface inside the usable area, so a panel or reserved edge
        // cannot clip the overlay, and centre the QML content in that area.
        lw->setMargins(QMargins(available.left() - geometry.left(),
                                available.top() - geometry.top(),
                                geometry.right() - available.right(),
                                geometry.bottom() - available.bottom()));
        lw->setScreen(screen);
    } else if (m_window) {
        m_window->setGeometry(available);
    }
#endif
    return screen;
}

bool OverlayWindow::refreshScreen()
{
    return selectScreen(nullptr) != nullptr;
}

bool OverlayWindow::showOverlay(QString *error)
{
    if (!m_window) {
        if (error)
            *error = QStringLiteral("The overlay window is not loaded.");
        return false;
    }
    m_hideTimer->stop();
    QScreen *screen = selectScreen(error);
    if (!screen)
        return false;
    if (!m_shown) {
        m_shown = true;
        m_window->show();
        m_window->requestActivate();
        qInfo("[ overlay ] shown on %s, %dx%d, layer-shell=%s",
              qPrintable(m_screenName), m_window->width(), m_window->height(),
              m_layerShell ? "yes" : "no");
        emit shownChanged(true);
    }
    setOpen(true);
    return true;
}

void OverlayWindow::setTestMode(bool value)
{
    if (m_testMode == value)
        return;
    m_testMode = value;
    emit testModeChanged();
}

void OverlayWindow::hideOverlay()
{
    if (!m_window)
        return;
    setOpen(false);
    if (m_shown)
        m_hideTimer->start();
}

void OverlayWindow::hideNow()
{
    m_hideTimer->stop();
    setOpen(false);
    if (m_window)
        m_window->hide();
    m_shown = false;
    emit shownChanged(false);
}

void OverlayWindow::setOpen(bool value)
{
    if (m_open == value)
        return;
    m_open = value;
    qInfo("[ overlay ] open=%s", value ? "true" : "false");
    emit openChanged();
}

} // namespace nb
