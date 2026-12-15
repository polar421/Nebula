// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 6 VR status, sources, profiles and diagnostics maps for MCP and QML.
#include "app/AppController.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonObject>
#include <QScreen>
#include <QStandardPaths>

#include <algorithm>

namespace nb {
namespace {

QString captureKindKeyLocal(CaptureKind kind)
{
    switch (kind) {
    case CaptureKind::Desktop: return QStringLiteral("desktop");
    case CaptureKind::Window: return QStringLiteral("window");
    case CaptureKind::PipeWireNode: return QStringLiteral("pipewire_node");
    case CaptureKind::VrMirror: return QStringLiteral("vr_mirror");
    case CaptureKind::TestPattern: return QStringLiteral("test_pattern");
    }
    return QStringLiteral("desktop");
}

bool vrAppNameMatchLocal(const QString &candidate, const QVector<VrAppInfo> &apps)
{
    const QString c = candidate.trimmed().toLower();
    if (c.isEmpty())
        return false;
    for (const VrAppInfo &a : apps) {
        const QStringList names{a.name, a.process, QFileInfo(a.exe).fileName(),
                                QFileInfo(a.exe).completeBaseName()};
        for (const QString &name : names) {
            const QString t = name.trimmed().toLower();
            if (t.size() < 2)
                continue;
            if (c == t || c.contains(t) || t.contains(c))
                return true;
        }
    }
    return false;
}

VrWindowInfo selectedWindowInfoLocal(const VrStatus &st, const QString &windowId)
{
    if (!windowId.isEmpty()) {
        for (const VrWindowInfo &w : st.windows)
            if (w.id == windowId)
                return w;
        return VrWindowInfo{};
    }
    for (const VrWindowInfo &w : st.windows)
        if (w.mirrorCandidate)
            return w;
    return VrWindowInfo{};
}

QVariantMap wivrnInfoMap(const VrWivrnInfo &w)
{
    QVariantMap m;
    m[QStringLiteral("installed")] = w.installed;
    m[QStringLiteral("server_running")] = w.serverRunning;
    m[QStringLiteral("dashboard_running")] = w.dashboardRunning;
    m[QStringLiteral("dbus_service")] = w.serviceRegistered;
    m[QStringLiteral("headset_connected")] = w.headsetConnected;
    m[QStringLiteral("session_running")] = w.sessionRunning;
    m[QStringLiteral("system_name")] = w.systemName;
    m[QStringLiteral("headset_name")] = w.headsetName;
    m[QStringLiteral("version")] = w.version;
    m[QStringLiteral("pairing_enabled")] = w.pairingEnabled;
    m[QStringLiteral("encryption_enabled")] = w.encryptionEnabled;
    m[QStringLiteral("debug_gui")] = w.debugGui;
    m[QStringLiteral("encoder")] = w.encoder;
    m[QStringLiteral("bitrate_bps")] = w.bitrateBps;
    m[QStringLiteral("preferred_refresh_rate")] = w.preferredRefreshRate;
    m[QStringLiteral("available_refresh_rates")] = w.availableRefreshRates;
    m[QStringLiteral("scale")] = w.scale;
    m[QStringLiteral("supported_codecs")] = w.supportedCodecs;
    m[QStringLiteral("openvr_compat_path")] = w.openvrCompatPath;
    m[QStringLiteral("openvr_compat_kind")] = w.openvrCompatKind;
    m[QStringLiteral("log_path")] = w.logPath;
    m[QStringLiteral("log_summary")] = w.logSummary;
    m[QStringLiteral("active_runtime_note")] = w.activeRuntimeNote;
    m[QStringLiteral("error")] = w.error;
    m[QStringLiteral("connection_transport_note")] =
        QStringLiteral("WiVRn D-Bus reports connection and session state, not wired or wireless "
                       "transport. Wired and wireless connections are detected the same way.");
    return m;
}

QVariantMap openVrInfoMap(const VrOpenVrInfo &v)
{
    QVariantMap m;
    m[QStringLiteral("config_found")] = v.configFound;
    m[QStringLiteral("runtime_available")] = v.runtimeAvailable;
    m[QStringLiteral("xrizer")] = v.xrizer;
    m[QStringLiteral("opencomposite")] = v.openComposite;
    m[QStringLiteral("steamvr")] = v.steamvr;
    m[QStringLiteral("config_path")] = v.configPath;
    m[QStringLiteral("runtime_path")] = v.runtimePath;
    m[QStringLiteral("vrclient_path")] = v.vrclientPath;
    m[QStringLiteral("compatibility_layer")] =
        v.xrizer ? QStringLiteral("xrizer")
                 : (v.openComposite ? QStringLiteral("OpenComposite")
                                    : (v.steamvr ? QStringLiteral("SteamVR") : QString()));
    return m;
}

QVariantMap appInfoMap(const VrAppInfo &a)
{
    QVariantMap m;
    m[QStringLiteral("name")] = a.name;
    m[QStringLiteral("process")] = a.process;
    m[QStringLiteral("exe")] = a.exe;
    m[QStringLiteral("pid")] = a.pid;
    m[QStringLiteral("api")] = a.api;
    m[QStringLiteral("runtime")] = a.runtime;
    m[QStringLiteral("started_ms")] = double(a.startedMs);
    return m;
}

QVariantMap windowInfoMap(const VrWindowInfo &w)
{
    QVariantMap m;
    m[QStringLiteral("id")] = w.id;
    m[QStringLiteral("caption")] = w.caption;
    m[QStringLiteral("app_name")] = w.appName;
    m[QStringLiteral("class")] = w.resourceClass;
    m[QStringLiteral("pid")] = w.pid;
    m[QStringLiteral("x")] = w.x;
    m[QStringLiteral("y")] = w.y;
    m[QStringLiteral("width")] = w.width;
    m[QStringLiteral("height")] = w.height;
    m[QStringLiteral("minimized")] = w.minimized;
    m[QStringLiteral("keep_above")] = w.keepAbove;
    m[QStringLiteral("skip_taskbar")] = w.skipTaskbar;
    m[QStringLiteral("mirror_candidate")] = w.mirrorCandidate;
    m[QStringLiteral("vr_candidate")] = w.vrCandidate;
    return m;
}

QVariantMap vrProfileObject(const VrProfile &p, bool active, const VrStatus &st)
{
    QVariantMap m;
    m[QStringLiteral("id")] = p.id;
    m[QStringLiteral("name")] = p.name;
    m[QStringLiteral("note")] = p.note;
    m[QStringLiteral("application")] = p.application;
    m[QStringLiteral("builtin")] = p.builtin;
    m[QStringLiteral("active")] = active;
    m[QStringLiteral("capture_mode")] = p.captureMode;
    m[QStringLiteral("has_source")] = p.hasSource;
    m[QStringLiteral("source_kind")] = captureKindKeyLocal(p.source.kind);
    m[QStringLiteral("source_label")] = p.source.label;
    QVariantMap v;
    v[QStringLiteral("width")] = p.video.width;
    v[QStringLiteral("height")] = p.video.height;
    v[QStringLiteral("fps")] = p.video.fps;
    v[QStringLiteral("codec")] = codecName(p.video.codec);
    v[QStringLiteral("encoder")] = int(p.video.encoder);
    v[QStringLiteral("bitrate_mode")] = bitrateModeName(p.video.mode);
    v[QStringLiteral("quality")] = qualityName(p.video.quality);
    v[QStringLiteral("bitrate_kbps")] = p.video.bitrateKbps;
    v[QStringLiteral("ten_bit")] = p.video.tenBit;
    v[QStringLiteral("range")] = p.video.range == ColorRange::Full
                                     ? QStringLiteral("full") : QStringLiteral("limited");
    v[QStringLiteral("color_format")] = p.video.colorFormat;
    v[QStringLiteral("scaling")] = p.video.scaling;
    v[QStringLiteral("encoder_preset")] = p.video.encoderPreset;
    v[QStringLiteral("custom_options")] = p.video.customOptions;
    v[QStringLiteral("crop_left")] = p.video.cropLeft;
    v[QStringLiteral("crop_top")] = p.video.cropTop;
    v[QStringLiteral("crop_right")] = p.video.cropRight;
    v[QStringLiteral("crop_bottom")] = p.video.cropBottom;
    v[QStringLiteral("aspect_ratio")] = p.video.aspectRatio;
    v[QStringLiteral("record_cursor")] = p.video.recordCursor;
    v[QStringLiteral("keyframe_seconds")] = p.video.keyframeSeconds;
    m[QStringLiteral("video")] = v;
    m[QStringLiteral("summary")] = QStringLiteral("%1x%2 · %3 FPS · %4 · %5")
                                       .arg(p.video.width).arg(p.video.height).arg(p.video.fps)
                                       .arg(codecName(p.video.codec))
                                       .arg(bitrateModeName(p.video.mode));
    m[QStringLiteral("application_running")] =
        !p.application.isEmpty() && vrAppNameMatchLocal(p.application, st.apps);
    return m;
}

} // namespace

QVariantMap AppController::vrStatusMap() const
{
    const VrStatus &st = m_vrManager.status();
    QVariantMap m;
    m[QStringLiteral("active")] = st.active;
    m[QStringLiteral("runtime_running")] = st.runtimeRunning;
    m[QStringLiteral("simulated")] = st.simulated;
    m[QStringLiteral("status_text")] = m_vrManager.statusText();
    m[QStringLiteral("runtime")] = st.runtimeName;
    m[QStringLiteral("runtime_name")] = st.runtimeName;
    m[QStringLiteral("active_runtime")] = st.activeRuntime;
    m[QStringLiteral("runtime_library")] = st.runtimeLibrary;
    m[QStringLiteral("runtime_source")] = st.runtimeSource;
    m[QStringLiteral("openxr_loader_available")] = st.openxrLoaderAvailable;
    QVariantList runtimes;
    for (const VrRuntimeInfo &r : st.runtimes) {
        QVariantMap rm;
        rm[QStringLiteral("name")] = r.name;
        rm[QStringLiteral("library_path")] = r.libraryPath;
        rm[QStringLiteral("file_path")] = r.filePath;
        rm[QStringLiteral("source")] = r.source;
        rm[QStringLiteral("version")] = r.version;
        rm[QStringLiteral("available")] = r.available;
        rm[QStringLiteral("active")] = r.active;
        runtimes.append(rm);
    }
    m[QStringLiteral("runtimes")] = runtimes;
    m[QStringLiteral("openvr")] = openVrInfoMap(st.openvr);
    m[QStringLiteral("wivrn")] = wivrnInfoMap(st.wivrnInfo);
    m[QStringLiteral("wivrn_installed")] = st.wivrnInfo.installed;
    m[QStringLiteral("wivrn_server_running")] = st.wivrnInfo.serverRunning;
    m[QStringLiteral("wivrn_dbus_service")] = st.wivrnInfo.serviceRegistered;

    const bool headset = st.wivrnInfo.headsetConnected;
    const bool session = st.wivrnInfo.sessionRunning;
    m[QStringLiteral("headset_connected")] = headset;
    m[QStringLiteral("headset_name")] = st.wivrnInfo.headsetName;
    m[QStringLiteral("system_name")] = st.wivrnInfo.systemName;
    m[QStringLiteral("session_running")] = session;
    QString sessionState;
    if (session)
        sessionState = QStringLiteral("session_running");
    else if (headset)
        sessionState = QStringLiteral("headset_connected");
    else if (!st.apps.isEmpty())
        sessionState = QStringLiteral("vr_application_running");
    else if (st.runtimeRunning)
        sessionState = QStringLiteral("runtime_running");
    else
        sessionState = QStringLiteral("idle");
    m[QStringLiteral("session_state")] = sessionState;
    m[QStringLiteral("session")] = QVariantMap{
        {QStringLiteral("state"), sessionState},
        {QStringLiteral("running"), session},
        {QStringLiteral("headset_connected"), headset},
        {QStringLiteral("vr_active"), st.active},
        {QStringLiteral("application_running"), !st.apps.isEmpty()},
        {QStringLiteral("refresh_reported"), st.wivrnInfo.preferredRefreshRate > 0.0}};
    m[QStringLiteral("headset")] = QVariantMap{
        {QStringLiteral("connected"), headset},
        {QStringLiteral("name"), st.wivrnInfo.headsetName},
        {QStringLiteral("system_name"), st.wivrnInfo.systemName},
        {QStringLiteral("reported_by"), st.wivrnInfo.installed ? QStringLiteral("wivrn_dbus")
                                                                : QStringLiteral("unavailable")},
        {QStringLiteral("note"), st.wivrnInfo.installed
             ? QStringLiteral("Headset connection state comes from the WiVRn D-Bus service.")
             : QStringLiteral("Headset connection state is not reported without WiVRn/OpenXR integration.")}};

    QVariantMap primaryApp;
    VrAppInfo app = st.app;
    if (app.name.isEmpty() && !st.apps.isEmpty())
        app = st.apps.first();
    if (!app.name.isEmpty())
        primaryApp = appInfoMap(app);
    m[QStringLiteral("application")] = primaryApp;
    m[QStringLiteral("application_name")] = app.name;
    QVariantList apps;
    for (const VrAppInfo &a : st.apps)
        apps.append(appInfoMap(a));
    m[QStringLiteral("applications")] = apps;
    QVariantList windows;
    for (const VrWindowInfo &w : st.windows)
        windows.append(windowInfoMap(w));
    m[QStringLiteral("windows")] = windows;
    m[QStringLiteral("mirror_note")] = st.mirrorNote;
    m[QStringLiteral("mirror_window_present")] = !selectedWindowInfoLocal(st, m_settings.vr.windowId).id.isEmpty();
    m[QStringLiteral("mirror_window_id")] = m_settings.vr.windowId;
    m[QStringLiteral("mirror_missing")] = m_vrMirrorMissing;

    const bool vrMode = vrModeActive();
    m[QStringLiteral("vr_mode")] = vrMode;
    m[QStringLiteral("vr_enabled")] = m_settings.vr.enabled;
    m[QStringLiteral("capture_mode")] = m_settings.vr.captureMode;
    QVariantMap src;
    src[QStringLiteral("kind")] = captureKindKeyLocal(m_settings.vr.mirror.kind);
    src[QStringLiteral("label")] = m_settings.vr.mirror.label;
    src[QStringLiteral("window_id")] = m_settings.vr.windowId;
    src[QStringLiteral("window_class")] = m_settings.vr.windowClass;
    src[QStringLiteral("window_pid")] = m_settings.vr.windowPid;
    src[QStringLiteral("source_width")] = m_settings.vr.sourceWidth;
    src[QStringLiteral("source_height")] = m_settings.vr.sourceHeight;
    src[QStringLiteral("configured")] = m_settings.vr.sourceConfigured;
    src[QStringLiteral("restore_token_present")] = !m_settings.vr.mirror.restoreToken.isEmpty();
    m[QStringLiteral("selected_source")] = src;
    m[QStringLiteral("capture_source")] = src;
    m[QStringLiteral("capture_running")] = m_capture.running();
    m[QStringLiteral("capture_starting")] = m_capture.busy();
    m[QStringLiteral("capture_fps")] = m_capture.capturedFps();
    m[QStringLiteral("recording_active")] = m_recorder != nullptr;
    m[QStringLiteral("streaming_active")] = m_streamer != nullptr;
    m[QStringLiteral("profile_name")] = m_settings.vr.profileName;
    m[QStringLiteral("active_profile_id")] = m_settings.vr.activeProfileId;
    m[QStringLiteral("eye_buffer_capture")] = QVariantMap{
        {QStringLiteral("supported"), st.eyeBufferCaptureSupported},
        {QStringLiteral("status"), st.eyeBufferStatus},
        {QStringLiteral("note"), st.eyeBufferNote},
        {QStringLiteral("investigation"), st.eyeBufferInvestigation}};
    m[QStringLiteral("direct_capture_supported")] = false;
    m[QStringLiteral("stereo_capture_supported")] = false;
    m[QStringLiteral("eye_buffer_supported")] = st.eyeBufferCaptureSupported;
    m[QStringLiteral("eye_buffer_status")] = st.eyeBufferStatus;
    m[QStringLiteral("eye_buffer_note")] = st.eyeBufferNote;
    m[QStringLiteral("mirror_capture_supported")] = true;
    m[QStringLiteral("errors")] = st.errors;
    m[QStringLiteral("refreshed_ms")] = double(st.refreshedMs);
    return m;
}

QVariantList AppController::vrSources() const
{
    const VrStatus &st = m_vrManager.status();
    const VrSettings &vr = m_settings.vr;
    QVariantList out;
    const VrWindowInfo selectedWin = selectedWindowInfoLocal(st, vr.windowId);

    auto selectedMatch = [&](const QString &kind, const QString &label, const QString &windowId) {
        if (!vrModeActive() && !vr.sourceConfigured)
            return false;
        if (vr.mirror.kind == CaptureKind::VrMirror && kind == QStringLiteral("mirror"))
            return (!vr.windowId.isEmpty() && vr.windowId == windowId)
                   || (vr.windowId.isEmpty() && vr.mirror.label == label && !selectedWin.id.isEmpty());
        if (vr.mirror.kind == CaptureKind::Window && kind == QStringLiteral("window"))
            return (!vr.windowId.isEmpty() && vr.windowId == windowId)
                   || (vr.windowId.isEmpty() && vr.mirror.label == label);
        if (vr.mirror.kind == CaptureKind::Desktop && kind == QStringLiteral("monitor"))
            return vr.mirror.label == label;
        if (vr.mirror.kind == CaptureKind::TestPattern && kind == QStringLiteral("test"))
            return true;
        return false;
    };

    for (QScreen *screen : QGuiApplication::screens()) {
        const QString name = screen->name();
        const QString label = QStringLiteral("Display: %1 (%2x%3)")
                                  .arg(name.isEmpty() ? screen->model() : name)
                                  .arg(screen->geometry().width())
                                  .arg(screen->geometry().height());
        QVariantMap m;
        m[QStringLiteral("id")] = QStringLiteral("display:") + name;
        m[QStringLiteral("kind")] = QStringLiteral("monitor");
        m[QStringLiteral("name")] = label;
        m[QStringLiteral("display_name")] = name;
        m[QStringLiteral("width")] = screen->geometry().width();
        m[QStringLiteral("height")] = screen->geometry().height();
        m[QStringLiteral("available")] = true;
        m[QStringLiteral("selected")] = selectedMatch(QStringLiteral("monitor"), label, QString());
        m[QStringLiteral("suggested")] = false;
        m[QStringLiteral("note")] = QStringLiteral("Monitor capture uses the system screen-sharing picker once, then reuses the portal restore token.");
        out.append(m);
    }

    const VrWindowInfo primary = m_vrManager.primaryMirrorWindow();
    for (const VrWindowInfo &w : st.windows) {
        const bool isMirror = w.mirrorCandidate;
        QVariantMap m;
        m[QStringLiteral("id")] = QStringLiteral("window:") + w.id;
        m[QStringLiteral("kind")] = isMirror ? QStringLiteral("mirror") : QStringLiteral("window");
        m[QStringLiteral("name")] = w.caption.isEmpty() ? w.appName : w.caption;
        m[QStringLiteral("caption")] = w.caption;
        m[QStringLiteral("app_name")] = w.appName;
        m[QStringLiteral("class")] = w.resourceClass;
        m[QStringLiteral("window_id")] = w.id;
        m[QStringLiteral("pid")] = w.pid;
        m[QStringLiteral("width")] = w.width;
        m[QStringLiteral("height")] = w.height;
        m[QStringLiteral("available")] = !w.minimized && w.width > 0 && w.height > 0;
        m[QStringLiteral("selected")] = selectedMatch(isMirror ? QStringLiteral("mirror") : QStringLiteral("window"),
                                                       w.caption, w.id);
        m[QStringLiteral("suggested")] = isMirror && primary.id == w.id;
        m[QStringLiteral("minimized")] = w.minimized;
        m[QStringLiteral("vr_candidate")] = w.vrCandidate;
        if (w.minimized)
            m[QStringLiteral("note")] = QStringLiteral("Window is minimized.");
        else if (isMirror)
            m[QStringLiteral("note")] = QStringLiteral("Detected VR mirror window candidate.");
        else if (w.vrCandidate)
            m[QStringLiteral("note")] = QStringLiteral("VR application window.");
        out.append(m);
    }

    // Keep the configured mirror visible even when the window probe cannot see
    // it right now (for example after the game window closed or was minimized).
    if (vr.mirror.kind == CaptureKind::VrMirror && !vr.mirror.label.isEmpty()
        && selectedWin.id.isEmpty()) {
        QVariantMap m;
        m[QStringLiteral("id")] = QStringLiteral("mirror:configured");
        m[QStringLiteral("kind")] = QStringLiteral("mirror");
        m[QStringLiteral("name")] = vr.mirror.label;
        m[QStringLiteral("caption")] = vr.mirror.label;
        m[QStringLiteral("class")] = vr.windowClass;
        m[QStringLiteral("window_id")] = vr.windowId;
        m[QStringLiteral("pid")] = vr.windowPid;
        m[QStringLiteral("width")] = vr.sourceWidth;
        m[QStringLiteral("height")] = vr.sourceHeight;
        m[QStringLiteral("available")] = !vr.mirror.restoreToken.isEmpty() || st.active;
        m[QStringLiteral("selected")] = vrModeActive() || vr.sourceConfigured;
        m[QStringLiteral("suggested")] = false;
        m[QStringLiteral("note")] = vr.windowId.isEmpty()
            ? QStringLiteral("Waiting for a detected mirror window; first capture opens the portal picker.")
            : QStringLiteral("Selected mirror window is not present. Waiting for it to reappear.");
        out.append(m);
    }

    auto addUnsupported = [&](const QString &id, const QString &kind, const QString &name,
                              const QString &why) {
        QVariantMap m;
        m[QStringLiteral("id")] = id;
        m[QStringLiteral("kind")] = kind;
        m[QStringLiteral("name")] = name;
        m[QStringLiteral("available")] = false;
        m[QStringLiteral("selected")] = false;
        m[QStringLiteral("suggested")] = false;
        m[QStringLiteral("status")] = QStringLiteral("unsupported");
        m[QStringLiteral("reason")] = why;
        m[QStringLiteral("note")] = why;
        out.append(m);
    };
    addUnsupported(QStringLiteral("direct:openxr"), QStringLiteral("direct"),
                   QStringLiteral("Direct OpenXR eye-buffer capture"),
                   st.eyeBufferNote);
    addUnsupported(QStringLiteral("stereo:side-by-side"), QStringLiteral("stereo"),
                   QStringLiteral("Side-by-side stereo / separate eyes"),
                   QStringLiteral("Stereo capture needs direct eye-buffer access, which is unsupported on WiVRn/Monado."));

    QVariantMap test;
    test[QStringLiteral("id")] = QStringLiteral("test:pattern");
    test[QStringLiteral("kind")] = QStringLiteral("test");
    test[QStringLiteral("name")] = QStringLiteral("Test pattern (diagnostic)");
    test[QStringLiteral("available")] = true;
    test[QStringLiteral("selected")] = vrModeActive() && vr.mirror.kind == CaptureKind::TestPattern;
    test[QStringLiteral("suggested")] = false;
    test[QStringLiteral("note")] = QStringLiteral("Synthetic pattern for checks and automated tests. It does not capture VR gameplay.");
    out.append(test);
    return out;
}

QVariantList AppController::vrProfiles() const
{
    const VrStatus &st = m_vrManager.status();
    const VrSettings &vr = m_settings.vr;
    QString activeId = vr.activeProfileId;
    if (activeId.isEmpty())
        activeId = vr.profileName;
    QVariantList out;
    const QVector<VrProfile> builtins = builtInVrProfiles();
    for (const VrProfile &p : builtins) {
        const bool active = p.id.compare(activeId, Qt::CaseInsensitive) == 0
                            || p.name.compare(vr.profileName, Qt::CaseInsensitive) == 0;
        out.append(vrProfileObject(p, active, st));
    }
    for (const VrProfile &p : vr.profiles)
        out.append(vrProfileObject(p, p.id.compare(activeId, Qt::CaseInsensitive) == 0, st));
    return out;
}

QVariantMap AppController::vrOpenXrMap() const
{
    const VrStatus &st = m_vrManager.status();
    QVariantList runtimes;
    QStringList available;
    for (const VrRuntimeInfo &r : st.runtimes) {
        QVariantMap rm;
        rm[QStringLiteral("name")] = r.name;
        rm[QStringLiteral("library_path")] = r.libraryPath;
        rm[QStringLiteral("file_path")] = r.filePath;
        rm[QStringLiteral("source")] = r.source;
        rm[QStringLiteral("version")] = r.version;
        rm[QStringLiteral("available")] = r.available;
        rm[QStringLiteral("active")] = r.active;
        runtimes.append(rm);
        if (r.available)
            available << r.name;
    }
    QStringList missing;
    if (!st.openxrLoaderAvailable)
        missing << QStringLiteral("OpenXR loader library (libopenxr_loader.so.1) was not found.");
    if (st.activeRuntime.isEmpty())
        missing << QStringLiteral("No active OpenXR runtime manifest is selected.");
    else if (!st.runtimeLibrary.isEmpty() && !QFileInfo::exists(st.runtimeLibrary))
        missing << QStringLiteral("Active OpenXR runtime library is missing: %1").arg(st.runtimeLibrary);
    QVariantMap m;
    m[QStringLiteral("active_runtime")] = st.activeRuntime;
    m[QStringLiteral("runtime_name")] = st.runtimeName;
    m[QStringLiteral("runtime_library")] = st.runtimeLibrary;
    m[QStringLiteral("runtime_source")] = st.runtimeSource;
    m[QStringLiteral("loader_available")] = st.openxrLoaderAvailable;
    m[QStringLiteral("runtime_selected")] = !st.activeRuntime.isEmpty();
    m[QStringLiteral("runtime_library_present")] = !st.runtimeLibrary.isEmpty()
                                                    && QFileInfo::exists(st.runtimeLibrary);
    m[QStringLiteral("runtimes")] = runtimes;
    m[QStringLiteral("available_runtimes")] = available;
    m[QStringLiteral("missing_components")] = missing;
    m[QStringLiteral("openvr")] = openVrInfoMap(st.openvr);
    m[QStringLiteral("openvr_compatibility")] = openVrInfoMap(st.openvr);
    m[QStringLiteral("compatibility_layer")] = openVrInfoMap(st.openvr).value(QStringLiteral("compatibility_layer"));
    m[QStringLiteral("session_running")] = st.wivrnInfo.sessionRunning;
    m[QStringLiteral("headset_connected")] = st.wivrnInfo.headsetConnected;
    m[QStringLiteral("eye_buffer_capture")] = QVariantMap{
        {QStringLiteral("supported"), st.eyeBufferCaptureSupported},
        {QStringLiteral("status"), st.eyeBufferStatus},
        {QStringLiteral("note"), st.eyeBufferNote},
        {QStringLiteral("investigation"), st.eyeBufferInvestigation},
        {QStringLiteral("left_eye"), QStringLiteral("unsupported")},
        {QStringLiteral("right_eye"), QStringLiteral("unsupported")},
        {QStringLiteral("stereo"), QStringLiteral("unsupported")},
        {QStringLiteral("synchronization"), QStringLiteral("not available without eye-buffer access")},
        {QStringLiteral("gpu_sharing"), QStringLiteral("not implemented; no runtime API exposes the swapchain to external processes")}};
    m[QStringLiteral("direct_capture_status")] = st.eyeBufferStatus;
    m[QStringLiteral("direct_capture_supported")] = false;
    m[QStringLiteral("note")] = QStringLiteral("Nebula reads the active runtime configuration but never changes or replaces it.");
    m[QStringLiteral("errors")] = st.errors;
    return m;
}

QVariantMap AppController::vrWivrnMap() const
{
    const VrWivrnInfo &w = m_vrManager.status().wivrnInfo;
    QVariantMap m = wivrnInfoMap(w);
    m[QStringLiteral("status")] = !w.installed
        ? QStringLiteral("not_installed")
        : (w.serverRunning ? (w.sessionRunning ? QStringLiteral("session_running")
                              : (w.headsetConnected ? QStringLiteral("headset_connected")
                                                    : QStringLiteral("server_running_no_headset")))
                           : QStringLiteral("server_not_running"));
    m[QStringLiteral("diagnostics")] = QVariantMap{
        {QStringLiteral("dbus_service"), w.serviceRegistered},
        {QStringLiteral("log_path"), w.logPath},
        {QStringLiteral("log_summary"), w.logSummary},
        {QStringLiteral("error"), w.error},
        {QStringLiteral("active_runtime_note"), w.activeRuntimeNote},
        {QStringLiteral("restart_performed"), false},
        {QStringLiteral("configuration_modified"), false}};
    return m;
}

QVariantMap AppController::vrDiagnosticsMap() const
{
    const VrStatus &st = m_vrManager.status();
    QVariantList checks;
    auto addCheck = [&checks](const QString &id, const QString &label, const QString &status,
                              const QString &detail) {
        checks.append(QVariantMap{{QStringLiteral("id"), id}, {QStringLiteral("label"), label},
                                  {QStringLiteral("status"), status},
                                  {QStringLiteral("detail"), detail}});
    };
    addCheck(QStringLiteral("openxr_loader"), QStringLiteral("OpenXR loader"),
             st.openxrLoaderAvailable ? QStringLiteral("ok") : QStringLiteral("error"),
             st.openxrLoaderAvailable ? QStringLiteral("OpenXR loader library found.")
                                      : QStringLiteral("OpenXR loader library not found."));
    addCheck(QStringLiteral("openxr_runtime"), QStringLiteral("Active OpenXR runtime"),
             st.activeRuntime.isEmpty() ? QStringLiteral("error")
                                        : (st.runtimeLibrary.isEmpty() || QFileInfo::exists(st.runtimeLibrary)
                                               ? QStringLiteral("ok") : QStringLiteral("error")),
             st.activeRuntime.isEmpty()
                 ? QStringLiteral("No active OpenXR runtime manifest found.")
                 : QStringLiteral("%1 (%2)").arg(st.runtimeName, st.runtimeLibrary));
    addCheck(QStringLiteral("wivrn_installed"), QStringLiteral("WiVRn installed"),
             st.wivrnInfo.installed ? QStringLiteral("ok") : QStringLiteral("info"),
             st.wivrnInfo.installed ? QStringLiteral("WiVRn %1").arg(st.wivrnInfo.version)
                                    : QStringLiteral("WiVRn not found (optional)."));
    addCheck(QStringLiteral("wivrn_service"), QStringLiteral("WiVRn service"),
             !st.wivrnInfo.installed ? QStringLiteral("info")
                                     : (st.wivrnInfo.serviceRegistered ? QStringLiteral("ok")
                                                                       : QStringLiteral("warn")),
             st.wivrnInfo.serviceRegistered
                 ? QStringLiteral("io.github.wivrn.Server is on the session bus.")
                 : (st.wivrnInfo.serverRunning ? QStringLiteral("WiVRn process found, D-Bus service not registered.")
                                               : QStringLiteral("WiVRn server is not running.")));
    addCheck(QStringLiteral("headset"), QStringLiteral("Headset connection"),
             !st.wivrnInfo.installed ? QStringLiteral("info")
                                     : (st.wivrnInfo.headsetConnected ? QStringLiteral("ok")
                                                                      : QStringLiteral("warn")),
             st.wivrnInfo.headsetConnected
                 ? QStringLiteral("%1 (%2)").arg(st.wivrnInfo.headsetName, st.wivrnInfo.systemName)
                 : QStringLiteral("No VR headset is connected."));
    addCheck(QStringLiteral("session"), QStringLiteral("VR session"),
             st.wivrnInfo.sessionRunning ? QStringLiteral("ok") : QStringLiteral("info"),
             st.wivrnInfo.sessionRunning ? QStringLiteral("A VR session is running.")
                                         : QStringLiteral("No VR session is running."));
    const QString compat = openVrInfoMap(st.openvr).value(QStringLiteral("compatibility_layer")).toString();
    addCheck(QStringLiteral("openvr"), QStringLiteral("OpenVR compatibility"),
             !st.openvr.configFound ? QStringLiteral("info")
                                    : (st.openvr.runtimeAvailable ? QStringLiteral("ok")
                                                                  : QStringLiteral("warn")),
             st.openvr.configFound
                 ? (compat.isEmpty() ? QStringLiteral("OpenVR config found but no runtime is available.")
                                     : QStringLiteral("OpenVR config uses %1 at %2").arg(compat, st.openvr.runtimePath))
                 : QStringLiteral("No OpenVR config found; native OpenXR applications do not need one."));
    const VrWindowInfo selectedWin = selectedWindowInfoLocal(st, m_settings.vr.windowId);
    addCheck(QStringLiteral("mirror_window"), QStringLiteral("VR mirror window"),
             (!m_settings.vr.windowId.isEmpty() && selectedWin.id.isEmpty())
                 ? QStringLiteral("warn")
                 : (!selectedWin.id.isEmpty() ? QStringLiteral("ok") : QStringLiteral("info")),
             !m_settings.vr.windowId.isEmpty() && selectedWin.id.isEmpty()
                 ? QStringLiteral("Selected mirror window is not present. Waiting for it to reappear.")
                 : (!selectedWin.id.isEmpty()
                        ? QStringLiteral("%1 (%2x%3)").arg(selectedWin.caption).arg(selectedWin.width).arg(selectedWin.height)
                        : st.mirrorNote.isEmpty()
                              ? QStringLiteral("No VR mirror window detected yet.")
                              : st.mirrorNote));
    addCheck(QStringLiteral("window_probe"), QStringLiteral("KWin window probe"),
             m_vrManager.windowsProbeSupported() ? QStringLiteral("ok")
                                                 : (st.active || st.wivrnInfo.sessionRunning
                                                        ? QStringLiteral("warn") : QStringLiteral("info")),
             m_vrManager.windowsProbeSupported()
                 ? QStringLiteral("KWin scripting window metadata probe is available.")
                 : (m_vrManager.windowsProbeError().isEmpty()
                        ? QStringLiteral("KDE Plasma/KWin window probing is not available on this desktop.")
                        : m_vrManager.windowsProbeError()));
    const bool portalKnown = m_capsReady;
    const bool portal = m_capsMap.value(QStringLiteral("portal")).toBool();
    addCheck(QStringLiteral("portal"), QStringLiteral("xdg-desktop-portal"),
             !portalKnown ? QStringLiteral("info") : (portal ? QStringLiteral("ok") : QStringLiteral("warn")),
             !portalKnown ? QStringLiteral("Portal availability is still being checked.")
                          : (portal ? QStringLiteral("Screen sharing portal is registered.")
                                    : QStringLiteral("xdg-desktop-portal is not registered; capture may fail.")));
    addCheck(QStringLiteral("direct_capture"), QStringLiteral("Direct OpenXR eye-buffer capture"),
             QStringLiteral("info"),
             QStringLiteral("Unsupported: %1").arg(st.eyeBufferNote));
    addCheck(QStringLiteral("capture"), QStringLiteral("VR capture"),
             m_vrCaptureLost ? QStringLiteral("warn")
                             : (m_capture.running() ? QStringLiteral("ok") : QStringLiteral("info")),
             m_vrCaptureLost ? QStringLiteral("Capture was lost; waiting for the mirror window to recover.")
                             : (m_capture.running() ? QStringLiteral("Capture is running.")
                                                    : QStringLiteral("Capture is not running.")));
    addCheck(QStringLiteral("overlay_exclusion"), QStringLiteral("Overlay capture exclusion"),
             m_settings.overlay.hideFromCapture ? QStringLiteral("ok") : QStringLiteral("warn"),
             m_settings.overlay.hideFromCapture
                 ? QStringLiteral("Overlay is hidden from capture by the KWin rule.")
                 : QStringLiteral("hide_from_capture is off; the overlay can appear in recorded footage."));
    const int vrAudioCount = vrAudioDevices().size();
    addCheck(QStringLiteral("audio"), QStringLiteral("VR audio devices"),
             vrAudioCount > 0 ? QStringLiteral("ok") : QStringLiteral("info"),
             QStringLiteral("%1 VR/desktop audio entries. %2")
                 .arg(vrAudioCount)
                 .arg(m_settings.vr.enabled ? QStringLiteral("VR audio routing is enabled.")
                                            : QStringLiteral("Enable VR or set a VR source to apply VR routing.")));

    QStringList issues;
    auto addIssue = [&issues](const QString &s) {
        if (!s.isEmpty() && !issues.contains(s))
            issues << s;
    };
    for (const QString &e : st.errors)
        addIssue(e);
    for (const QString &w : st.wivrnInfo.logSummary)
        Q_UNUSED(w);
    if (!st.wivrnInfo.error.isEmpty())
        addIssue(st.wivrnInfo.error);
    const QVariantMap assessment = vrCaptureInfoMap();
    for (const QVariant &w : assessment.value(QStringLiteral("warnings")).toList())
        addIssue(w.toString());
    const QVariantMap perf = vrPerformanceMap();
    for (const QVariant &w : perf.value(QStringLiteral("warnings")).toList())
        addIssue(w.toString());
    if (!m_vrMirrorMissing)
        ;
    else
        addIssue(QStringLiteral("The selected VR mirror window disappeared. Waiting for it to reappear."));
    if (!m_settings.vr.enabled)
        addIssue(QStringLiteral("VR mode is off. Select a VR source or enable VR to use VR capture settings."));

    QVariantMap m;
    m[QStringLiteral("checks")] = checks;
    m[QStringLiteral("issues")] = issues;
    m[QStringLiteral("warnings")] = issues;
    m[QStringLiteral("status")] = vrStatusMap();
    m[QStringLiteral("openxr")] = vrOpenXrMap();
    m[QStringLiteral("openvr")] = openVrInfoMap(st.openvr);
    m[QStringLiteral("wivrn")] = vrWivrnMap();
    m[QStringLiteral("capture")] = vrCaptureInfoMap();
    m[QStringLiteral("performance")] = perf;
    m[QStringLiteral("audio")] = vrAudioSettingsMap();
    m[QStringLiteral("capture_modes")] = QVariantList{
        QVariantMap{{QStringLiteral("mode"), QStringLiteral("A")}, {QStringLiteral("id"), QStringLiteral("mirror")},
                    {QStringLiteral("name"), QStringLiteral("Desktop mirror capture")},
                    {QStringLiteral("status"), QStringLiteral("supported")},
                    {QStringLiteral("note"), QStringLiteral("Primary supported path: capture the game's desktop window or display.")}},
        QVariantMap{{QStringLiteral("mode"), QStringLiteral("B")}, {QStringLiteral("id"), QStringLiteral("direct")},
                    {QStringLiteral("name"), QStringLiteral("Direct OpenXR capture")},
                    {QStringLiteral("status"), QStringLiteral("unsupported")},
                    {QStringLiteral("note"), st.eyeBufferNote}},
        QVariantMap{{QStringLiteral("mode"), QStringLiteral("C")}, {QStringLiteral("id"), QStringLiteral("stereo")},
                    {QStringLiteral("name"), QStringLiteral("Advanced stereo capture")},
                    {QStringLiteral("status"), QStringLiteral("unsupported")},
                    {QStringLiteral("note"), QStringLiteral("Needs direct eye-buffer capture; not available on WiVRn/Monado.")}}};
    m[QStringLiteral("test_state_file")] = qEnvironmentVariableIsSet("NEBULA_TEST_VR_STATE_FILE")
        ? qEnvironmentVariable("NEBULA_TEST_VR_STATE_FILE") : QString();
    m[QStringLiteral("simulated")] = st.simulated;
    m[QStringLiteral("note")] = QStringLiteral("Nebula never replaces or modifies WiVRn, xrizer, OpenComposite or the active OpenXR runtime. Direct OpenXR eye-buffer capture is reported as unsupported.");
    return m;
}

QVariantMap AppController::refreshVrSources()
{
    m_vrManager.refreshSources(true);
    autoSelectVrMirror();
    emit vrStatusChanged();
    emit captureChanged();
    QVariantMap out;
    out[QStringLiteral("sources")] = vrSources();
    out[QStringLiteral("status")] = vrStatusMap();
    out[QStringLiteral("mirror_note")] = m_vrManager.status().mirrorNote;
    out[QStringLiteral("window_probe_supported")] = m_vrManager.windowsProbeSupported();
    out[QStringLiteral("window_probe_error")] = m_vrManager.windowsProbeError();
    return out;
}

} // namespace nb
