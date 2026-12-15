// SPDX-License-Identifier: GPL-3.0-or-later
#include "app/AppController.h"
#include "app/SelfTest.h"
#include "control/Control.h"
#include "core/Core.h"
#include "core/TestAuthorization.h"
#include "engine/EngineIpc.h"
#include "mcp/McpServer.h"
#include "overlay/OverlayWindow.h"

#include <QCommandLineParser>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QTimer>

#include <memory>

extern "C" {
#include <libavutil/log.h>
}

#include <unistd.h>

// Some launchers start the headless server with a reduced environment. PipeWire
// and the desktop portal find the session through XDG_RUNTIME_DIR and the session
// bus, so derive both from the user id when the launcher left them out. This keeps
// the MCP launch config unchanged and still gives the engine audio devices,
// application streams and the portal.
static void fillSessionEnvironment()
{
    QString runtime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (runtime.isEmpty()) {
        runtime = QStringLiteral("/run/user/%1").arg(::geteuid());
        if (!QFileInfo(runtime).isDir())
            return;
        qputenv("XDG_RUNTIME_DIR", QFile::encodeName(runtime));
    }
    if (qEnvironmentVariableIsEmpty("DBUS_SESSION_BUS_ADDRESS")) {
        const QString bus = runtime + QStringLiteral("/bus");
        if (QFileInfo(bus).exists())
            qputenv("DBUS_SESSION_BUS_ADDRESS",
                    QFile::encodeName(QStringLiteral("unix:path=%1").arg(bus)));
    }
}

int main(int argc, char *argv[])
{
    bool headlessMcp = false;
    for (int i = 1; i < argc; ++i) {
        if (qstrcmp(argv[i], "mcp") == 0 || qstrcmp(argv[i], "--mcp") == 0) {
            headlessMcp = true;
            break;
        }
    }
    if (headlessMcp)
        fillSessionEnvironment();

    if (headlessMcp && !qEnvironmentVariableIsSet("QT_QPA_PLATFORM")
        && qEnvironmentVariable("DISPLAY").isEmpty()
        && qEnvironmentVariable("WAYLAND_DISPLAY").isEmpty())
        qputenv("QT_QPA_PLATFORM", "offscreen");

    QGuiApplication app(argc, argv);
    QGuiApplication::setApplicationName(QStringLiteral("nebula"));
    QGuiApplication::setApplicationDisplayName(QStringLiteral("Nebula"));
    QGuiApplication::setOrganizationName(QStringLiteral("Nebula"));
    QGuiApplication::setApplicationVersion(QStringLiteral("1.0.0"));
    QGuiApplication::setDesktopFileName(QStringLiteral("nebula"));
    QGuiApplication::setWindowIcon(QIcon(QStringLiteral(":/icons/nebula.svg")));

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("Nebula - Linux recording and streaming for gaming and VR"));
    parser.addHelpOption();
    parser.addVersionOption();
    QCommandLineOption selfTest(QStringLiteral("self-test"),
                                QStringLiteral("Record the test pattern and verify the file."));
    QCommandLineOption probe(QStringLiteral("probe"),
                             QStringLiteral("Print detected hardware encoders and exit."));
    QCommandLineOption crashWriter(QStringLiteral("crash-writer"),
                                   QStringLiteral("Internal: record until killed (recovery test)."));
    QCommandLineOption output(QStringLiteral("output"), QStringLiteral("Output folder."),
                              QStringLiteral("path"));
    QCommandLineOption seconds(QStringLiteral("seconds"), QStringLiteral("Duration in seconds."),
                               QStringLiteral("n"), QStringLiteral("4"));
    QCommandLineOption recover(QStringLiteral("recover"),
                               QStringLiteral("Repair recordings left by a crash in this folder."),
                               QStringLiteral("path"));
    QCommandLineOption page(QStringLiteral("page"),
                            QStringLiteral("Open the window on this page (0-9)."),
                            QStringLiteral("n"));
    QCommandLineOption screenshot(QStringLiteral("screenshot"),
                                  QStringLiteral("Save a window screenshot and exit (testing aid)."),
                                  QStringLiteral("path"));
    QCommandLineOption demo(QStringLiteral("demo"),
                            QStringLiteral("Start the test pattern preview on launch (testing aid)."));
    QCommandLineOption showOverlay(QStringLiteral("show-overlay"),
                                   QStringLiteral("Open the gaming overlay on launch (testing aid)."));
    QCommandLineOption overlayShot(QStringLiteral("overlay-shot"),
                                   QStringLiteral("Save a render of the overlay and exit (testing aid)."),
                                   QStringLiteral("path"));
    QCommandLineOption mcp(QStringLiteral("mcp"),
                           QStringLiteral("Run the MCP server on stdin/stdout without a window."));
    QCommandLineOption permissions(
        QStringLiteral("permissions"),
        QStringLiteral("MCP permission mode: read-only, controlled or full."),
        QStringLiteral("mode"), QStringLiteral("controlled"));
    QCommandLineOption trusted(
        QStringLiteral("trusted"),
        QStringLiteral("Skip confirmation for destructive MCP actions. Only for local automation."));
    parser.addOption(selfTest);
    parser.addOption(probe);
    parser.addOption(crashWriter);
    parser.addOption(recover);
    parser.addOption(page);
    parser.addOption(screenshot);
    parser.addOption(demo);
    parser.addOption(showOverlay);
    parser.addOption(overlayShot);
    parser.addOption(output);
    parser.addOption(seconds);
    parser.addOption(mcp);
    parser.addOption(permissions);
    parser.addOption(trusted);
    parser.addPositionalArgument(QStringLiteral("mode"),
                                 QStringLiteral("Use 'mcp' to run the MCP server."));
    parser.process(app);

    nb::installLogHandler();

    if (parser.isSet(probe))
        return nb::runCapabilityProbe();

    const QString outDir = parser.isSet(output) ? parser.value(output) : nb::defaultRecordingsDir();
    const int secondsValue = std::clamp(parser.value(seconds).toInt(), 1, 600);
    if (parser.isSet(selfTest))
        return nb::runSelfTest(outDir, secondsValue);
    if (parser.isSet(crashWriter))
        return nb::runCrashWriter(outDir, secondsValue);
    if (parser.isSet(recover))
        return nb::runRecovery(parser.value(recover));

    const bool serveMcp = parser.isSet(mcp)
                          || parser.positionalArguments().value(0) == QLatin1String("mcp");
    if (serveMcp) {
        // FFmpeg can print the full RTMP URL, including the key, to stderr.
        // The app still reports the useful muxer error through the tool result.
        av_log_set_level(AV_LOG_QUIET);
        const QString mode = parser.value(permissions).trimmed().toLower();
        nb::Control::Permission permission = nb::Control::Permission::Controlled;
        if (mode == QLatin1String("read-only") || mode == QLatin1String("readonly")
            || mode == QLatin1String("read_only"))
            permission = nb::Control::Permission::ReadOnly;
        else if (mode == QLatin1String("controlled"))
            permission = nb::Control::Permission::Controlled;
        else if (mode == QLatin1String("full"))
            permission = nb::Control::Permission::Full;
        else {
            std::fprintf(stderr, "nebula mcp: unknown permission mode '%s'\n", qPrintable(mode));
            return 2;
        }
        const bool isTrusted = parser.isSet(trusted);

        // Attach to the running GUI or headless engine when one exists. The
        // bridge is a client only and never creates a second AppController.
        nb::EngineClientBridge bridge;
        QString bridgeError;
        if (bridge.attach(mode, isTrusted, &bridgeError)) {
            std::fprintf(stderr, "nebula mcp: permissions=%s trusted=%s attached to shared engine\n",
                         qPrintable(mode), isTrusted ? "yes" : "no");
            bridge.start();
            return app.exec();
        }
        bool liveEngine = false;
        QString probeError;
        nb::probeEngine(&liveEngine, &probeError);
        if (liveEngine) {
            std::fprintf(stderr, "nebula mcp: %s\n", qPrintable(bridgeError.isEmpty() ? probeError : bridgeError));
            return 1;
        }

        // No engine is running: this process is the single authoritative
        // headless engine for tests and automation. It also hosts the engine
        // socket so further MCP clients attach to the same engine.
        nb::AppController controller;
        nb::Control control(&controller);
        control.setPermission(permission);
        control.setTrusted(isTrusted);
        controller.setHeadless(true);
        if (qEnvironmentVariableIsSet("NEBULA_TEST_AUTHORIZATION")) {
            const nb::TestAuthorization auth = nb::TestAuthorization::fromEnvironment();
            std::fprintf(stderr, "nebula mcp: %s\n", qPrintable(auth.summary()));
        }
        controller.init();
        nb::EngineIpcServer engineServer(&controller);
        QString engineError;
        if (!engineServer.start(&engineError)) {
            std::fprintf(stderr, "nebula mcp: %s\n", qPrintable(engineError));
            return 1;
        }
        nb::McpServer server(&controller, &control);
        QString error;
        if (!server.start(&error)) {
            std::fprintf(stderr, "nebula mcp: %s\n", qPrintable(error));
            return 1;
        }
        // A disconnected MCP client must not stop an active recording or
        // stream owned by the authoritative engine.
        QObject::connect(&server, &nb::McpServer::clientClosed, &app, [&controller]() {
            if (!controller.isRecording() && !controller.isStreaming() && !controller.isBusy())
                QCoreApplication::quit();
        });
        std::fprintf(stderr, "nebula mcp: permissions=%s trusted=%s recordings=%s engine_pid=%lld\n",
                     qPrintable(mode), isTrusted ? "yes" : "no",
                     qPrintable(controller.recordingsDir()), static_cast<long long>(::getpid()));
        return app.exec();
    }

    // Single-instance protection for the GUI: do not start a second engine
    // when the headless MCP engine already owns recording/streaming resources.
    if (nb::engineIsRunning()) {
        qCritical("Another Nebula engine is already running. Close it or attach through MCP instead of starting a second engine.");
        return 1;
    }

    QQuickStyle::setStyle(QStringLiteral("Basic"));
    // Declared before the engine so that the QML window is destroyed first and
    // no binding sees a null App during shutdown.
    nb::AppController controller;
    QQmlApplicationEngine engine;
    QObject::connect(
        &engine, &QQmlApplicationEngine::objectCreationFailed, &app,
        []() {
            qCritical("The user interface could not be loaded.");
            QCoreApplication::exit(1);
        },
        Qt::QueuedConnection);

    controller.init();
    controller.registerImageProviders(&engine);
    engine.rootContext()->setContextProperty(QStringLiteral("App"), &controller);

    engine.loadFromModule("Nebula", "Main");
    if (engine.rootObjects().isEmpty())
        return 1;

    // The overlay uses the QML engine, so it must be destroyed before the engine.
    auto overlay = std::make_unique<nb::OverlayWindow>(&controller, &engine);
    controller.setOverlayWindow(overlay.get());
    qInfo("[ overlay ] backend: %s, monitor: %s", qPrintable(overlay->backend()),
          qPrintable(overlay->screenName()));

    nb::EngineIpcServer engineServer(&controller);
    QString engineError;
    if (!engineServer.start(&engineError)) {
        qCritical("%s", qPrintable(engineError));
        return 1;
    }

    if (parser.isSet(page)) {
        const int index = std::clamp(parser.value(page).toInt(), 0, 9);
        if (QObject *nav = engine.singletonInstance<QObject *>(QStringLiteral("Nebula"),
                                                               QStringLiteral("Nav")))
            nav->setProperty("page", index);
    }

    if (parser.isSet(demo))
        QTimer::singleShot(300, &controller, [&controller]() { controller.useTestPattern(); });

    if (parser.isSet(showOverlay) || parser.isSet(overlayShot))
        QTimer::singleShot(900, &controller, [&controller]() { controller.showOverlay(); });

    if (parser.isSet(overlayShot)) {
        const QString path = parser.value(overlayShot);
        nb::OverlayWindow *overlayPtr = overlay.get();
        QTimer::singleShot(2200, &app, [overlayPtr, path]() {
            const QImage image = overlayPtr->grab();
            qInfo("[ overlay ] grabbed %dx%d", image.width(), image.height());
            if (!image.save(path))
                qWarning("Could not save the overlay render to %s", qPrintable(path));
            QCoreApplication::quit();
        });
    }

    if (parser.isSet(screenshot)) {
        const QString path = parser.value(screenshot);
        QTimer::singleShot(4000, &app, [&engine, path]() {
            if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0))) {
                const QImage image = window->grabWindow();
                if (!image.save(path))
                    qWarning("Could not save the screenshot to %s", qPrintable(path));
            }
            QCoreApplication::quit();
        });
    }
    return app.exec();
}
