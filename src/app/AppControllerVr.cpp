// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 6 VR integration on AppController: VR audio routing, status maps,
// source assessment, performance and diagnostics. Kept separate from the
// Phase 1-5 controller code so desktop behavior stays easy to audit.
#include "app/AppController.h"

#include "config/BitratePlanner.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonObject>
#include <QScreen>
#include <QSet>
#include <QStandardPaths>

#include <algorithm>
#include <cmath>

namespace nb {
namespace {

QString captureKindKey(CaptureKind kind)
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

bool isVrAudioNode(const AudioNodeInfo &n)
{
    const QString text = (n.nodeName + QLatin1Char(' ') + n.label + QLatin1Char(' ')
                          + n.appName + QLatin1Char(' ') + n.sinkName).toLower();
    return text.contains(QStringLiteral("wivrn")) || text.contains(QStringLiteral("monado"));
}

bool vrAppNameMatch(const QString &candidate, const QVector<VrAppInfo> &apps)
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

bool audioAppMatchesSingle(const AudioNodeInfo &app, const VrAppInfo &a)
{
    if (a.pid > 0 && app.processId == a.pid)
        return true;
    const QVector<VrAppInfo> single{a};
    for (const QString &field : {app.appName, app.appId, app.nodeName, app.label}) {
        if (vrAppNameMatch(field, single))
            return true;
    }
    return false;
}

bool audioAppMatchesVr(const AudioNodeInfo &app, const VrStatus &st)
{
    for (const VrAppInfo &a : st.apps) {
        if (audioAppMatchesSingle(app, a))
            return true;
    }
    return false;
}

QVariantMap appMap(const VrAppInfo &a)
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

QVariantMap windowMap(const VrWindowInfo &w)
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

QVariantMap wivrnMap(const VrWivrnInfo &w)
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
                       "transport. Wired and wireless sessions are detected the same way.");
    return m;
}

QVariantMap openvrMap(const VrOpenVrInfo &v)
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

QVariantMap runtimeMap(const VrRuntimeInfo &r)
{
    QVariantMap m;
    m[QStringLiteral("name")] = r.name;
    m[QStringLiteral("library_path")] = r.libraryPath;
    m[QStringLiteral("file_path")] = r.filePath;
    m[QStringLiteral("source")] = r.source;
    m[QStringLiteral("version")] = r.version;
    m[QStringLiteral("available")] = r.available;
    m[QStringLiteral("active")] = r.active;
    return m;
}

QVariantMap profileMap(const VrProfile &p, bool active, const VrStatus &st)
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
    QVariantMap src;
    src[QStringLiteral("kind")] = captureKindKey(p.source.kind);
    src[QStringLiteral("label")] = p.source.label;
    m[QStringLiteral("source")] = src;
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
        !p.application.isEmpty() && vrAppNameMatch(p.application, st.apps);
    return m;
}

bool selectedWindow(const VrStatus &st, const QString &windowId, VrWindowInfo *out)
{
    if (!windowId.isEmpty()) {
        for (const VrWindowInfo &w : st.windows) {
            if (w.id == windowId) {
                if (out)
                    *out = w;
                return true;
            }
        }
        return false;
    }
    for (const VrWindowInfo &w : st.windows) {
        if (w.mirrorCandidate) {
            if (out)
                *out = w;
            return true;
        }
    }
    return false;
}

} // namespace

// ------------------------------------------------------------ audio routing --

AudioProfile AppController::effectiveAudioProfile(const AudioProfile &base, bool recording) const
{
    AudioProfile p = base;
    const VrSettings &vr = m_settings.vr;
    const VrStatus &st = m_vrManager.status();
    if (!vr.enabled || !(vrModeActive() || st.active))
        return p;

    const bool includeGame = recording ? vr.gameAudioRecording : vr.gameAudioStreaming;
    const bool includeHeadsetMic = recording ? vr.headsetMicRecording : vr.headsetMicStreaming;
    const bool includeVirtualSpeaker = recording ? vr.virtualSpeakerRecording
                                                 : vr.virtualSpeakerStreaming;

    QString headsetMic;
    for (const AudioNodeInfo &n : m_audio.sources()) {
        if (isVrAudioNode(n)) {
            headsetMic = n.nodeName;
            break;
        }
    }
    QString virtualSink;
    for (const AudioNodeInfo &n : m_audio.sinks()) {
        if (isVrAudioNode(n)) {
            virtualSink = n.nodeName;
            break;
        }
    }

    p.extraMics.removeIf([&](const QString &n) { return n == headsetMic && !includeHeadsetMic; });
    if (!headsetMic.isEmpty()) {
        if (!includeHeadsetMic) {
            p.extraMics.removeAll(headsetMic);
            if (p.micNode == headsetMic) {
                p.micNode.clear();
                p.micLabel.clear();
            }
        } else if (p.micNode == headsetMic) {
            // The VR headset microphone toggle works even when the desktop
            // microphone is normally off.
            p.micEnabled = true;
            p.extraMics.removeAll(headsetMic);
        } else {
            // The audio engine only opens microphone nodes for an enabled mic
            // profile, so enable the mic path and add the headset as an extra.
            p.micEnabled = true;
            if (p.micNode.isEmpty()) {
                p.micNode = headsetMic;
                p.micLabel = headsetMic;
            } else if (!p.extraMics.contains(headsetMic)) {
                p.extraMics.append(headsetMic);
            }
        }
    }

    const QString previousSink = p.desktopSink;
    if (!virtualSink.isEmpty()) {
        if (includeVirtualSpeaker && p.desktopEnabled) {
            p.desktopSink = virtualSink;
        } else if (!includeVirtualSpeaker && p.desktopSink == virtualSink) {
            auto isVrSinkName = [](const QString &node) {
                const QString n = node.toLower();
                return n.contains(QStringLiteral("wivrn")) || n.contains(QStringLiteral("monado"));
            };
            QString fallback;
            if (!previousSink.isEmpty() && previousSink != virtualSink
                && !isVrSinkName(previousSink))
                fallback = previousSink;
            if (fallback.isEmpty() && !m_audio.defaultSinkNode().isEmpty()
                && m_audio.defaultSinkNode() != virtualSink) {
                const AudioNodeInfo d = m_audio.findSink(m_audio.defaultSinkNode());
                if (d.nodeName.isEmpty() || !isVrAudioNode(d))
                    fallback = m_audio.defaultSinkNode();
            }
            if (fallback.isEmpty()) {
                for (const AudioNodeInfo &n : m_audio.sinks()) {
                    if (!isVrAudioNode(n)) {
                        fallback = n.nodeName;
                        break;
                    }
                }
            }
            if (fallback.isEmpty())
                p.desktopEnabled = false;
            else
                p.desktopSink = fallback;
        }
    }

    if (!st.apps.isEmpty()) {
        for (const AudioNodeInfo &app : m_audio.apps()) {
            if (!audioAppMatchesVr(app, st))
                continue;
            const AppSelection *existing = findAppSelection(p, app.appName, app.nodeName, app.appId);
            const double volume = existing ? existing->volume : 1.0;
            setAppSelection(p, app.appName, app.nodeName, app.displayName(), includeGame, volume,
                            app.appId, app.icon, app.processId);
        }
    }
    return p;
}

QVariantList AppController::vrAudioDevices() const
{
    const VrStatus &st = m_vrManager.status();
    const AudioProfile rec = effectiveAudioProfile(m_settings.recordingAudio, true);
    const AudioProfile stream = effectiveAudioProfile(m_settings.streamingAudio, false);
    QVariantList out;

    auto micSelected = [](const AudioProfile &p, const QString &node) {
        return p.micEnabled && !p.micMuted
               && (p.micNode == node || p.extraMics.contains(node));
    };
    auto sinkSelected = [this](const AudioProfile &p, const QString &node) {
        const QString target = p.desktopSink.isEmpty() ? m_audio.defaultSinkNode() : p.desktopSink;
        return p.desktopEnabled && !p.desktopMuted && target == node;
    };
    auto appSelected = [](const AudioProfile &p, const AudioNodeInfo &app) {
        if (!p.appsEnabled || p.appsMuted || app.nodeName.isEmpty())
            return false;
        return appIncludedInProfile(p, app.appName, app.nodeName, nullptr, nullptr, app.appId);
    };
    auto roleLabel = [](bool recOn, bool streamOn, bool available) {
        if (!available)
            return QStringLiteral("Unavailable");
        if (recOn && streamOn)
            return QStringLiteral("Included in recording and streaming");
        if (recOn)
            return QStringLiteral("Included in recording only");
        if (streamOn)
            return QStringLiteral("Included in streaming only");
        return QStringLiteral("Excluded");
    };

    bool hasVrMic = false;
    bool hasVrSink = false;
    bool hasVrAppStream = false;

    for (const AudioNodeInfo &n : m_audio.sources()) {
        const bool vr = isVrAudioNode(n);
        hasVrMic = hasVrMic || vr;
        QVariantMap m;
        m[QStringLiteral("id")] = QStringLiteral("mic:") + n.nodeName;
        m[QStringLiteral("kind")] = QStringLiteral("microphone");
        m[QStringLiteral("role")] = vr ? QStringLiteral("headset_microphone")
                                       : QStringLiteral("microphone");
        m[QStringLiteral("name")] = n.displayName();
        m[QStringLiteral("node")] = n.nodeName;
        m[QStringLiteral("available")] = n.connected();
        m[QStringLiteral("vr_related")] = vr;
        m[QStringLiteral("sample_rate")] = n.sampleRate;
        m[QStringLiteral("channels")] = n.channels;
        const bool r = micSelected(rec, n.nodeName);
        const bool s = micSelected(stream, n.nodeName);
        m[QStringLiteral("recording_included")] = r;
        m[QStringLiteral("streaming_included")] = s;
        m[QStringLiteral("recording_routing")] = roleLabel(r, s, n.connected());
        m[QStringLiteral("streaming_routing")] = s ? QStringLiteral("Included") : QStringLiteral("Excluded");
        out.append(m);
    }
    if (!hasVrMic) {
        QVariantMap m;
        m[QStringLiteral("id")] = QStringLiteral("mic:wivrn-headset");
        m[QStringLiteral("kind")] = QStringLiteral("microphone");
        m[QStringLiteral("role")] = QStringLiteral("headset_microphone");
        m[QStringLiteral("name")] = QStringLiteral("VR headset microphone (WiVRn/Monado)");
        m[QStringLiteral("node")] = QString();
        m[QStringLiteral("available")] = false;
        m[QStringLiteral("vr_related")] = true;
        m[QStringLiteral("recording_included")] = false;
        m[QStringLiteral("streaming_included")] = false;
        m[QStringLiteral("recording_routing")] = QStringLiteral("Unavailable");
        m[QStringLiteral("streaming_routing")] = QStringLiteral("Unavailable");
        m[QStringLiteral("note")] = QStringLiteral("No WiVRn/Monado microphone node is present in PipeWire.");
        out.append(m);
    }
    for (const AudioNodeInfo &n : m_audio.sinks()) {
        const bool vr = isVrAudioNode(n);
        hasVrSink = hasVrSink || vr;
        QVariantMap m;
        m[QStringLiteral("id")] = QStringLiteral("sink:") + n.nodeName;
        m[QStringLiteral("kind")] = QStringLiteral("sink");
        m[QStringLiteral("role")] = vr ? QStringLiteral("wivrn_virtual_speaker")
                                       : QStringLiteral("output");
        m[QStringLiteral("name")] = n.displayName();
        m[QStringLiteral("node")] = n.nodeName;
        m[QStringLiteral("available")] = n.connected();
        m[QStringLiteral("vr_related")] = vr;
        m[QStringLiteral("sample_rate")] = n.sampleRate;
        m[QStringLiteral("channels")] = n.channels;
        const bool r = sinkSelected(rec, n.nodeName);
        const bool s = sinkSelected(stream, n.nodeName);
        m[QStringLiteral("recording_included")] = r;
        m[QStringLiteral("streaming_included")] = s;
        m[QStringLiteral("recording_routing")] = roleLabel(r, s, n.connected());
        m[QStringLiteral("streaming_routing")] = s ? QStringLiteral("Included") : QStringLiteral("Excluded");
        out.append(m);
    }
    if (!hasVrSink) {
        QVariantMap m;
        m[QStringLiteral("id")] = QStringLiteral("sink:wivrn-speaker");
        m[QStringLiteral("kind")] = QStringLiteral("sink");
        m[QStringLiteral("role")] = QStringLiteral("wivrn_virtual_speaker");
        m[QStringLiteral("name")] = QStringLiteral("WiVRn virtual speaker (WiVRn/Monado)");
        m[QStringLiteral("node")] = QString();
        m[QStringLiteral("available")] = false;
        m[QStringLiteral("vr_related")] = true;
        m[QStringLiteral("recording_included")] = false;
        m[QStringLiteral("streaming_included")] = false;
        m[QStringLiteral("recording_routing")] = QStringLiteral("Unavailable");
        m[QStringLiteral("streaming_routing")] = QStringLiteral("Unavailable");
        m[QStringLiteral("note")] = QStringLiteral("No WiVRn/Monado virtual output sink is present in PipeWire.");
        out.append(m);
    }
    for (const AudioNodeInfo &n : m_audio.apps()) {
        const bool vrApp = audioAppMatchesVr(n, st);
        hasVrAppStream = hasVrAppStream || vrApp;
        QVariantMap m;
        m[QStringLiteral("id")] = QStringLiteral("app:") + n.nodeName;
        m[QStringLiteral("kind")] = QStringLiteral("application");
        m[QStringLiteral("role")] = vrApp ? QStringLiteral("vr_game_audio")
                                          : QStringLiteral("application");
        m[QStringLiteral("name")] = n.displayName();
        m[QStringLiteral("node")] = n.nodeName;
        m[QStringLiteral("app_name")] = n.appName;
        m[QStringLiteral("app_id")] = n.appId;
        m[QStringLiteral("pid")] = n.processId;
        m[QStringLiteral("sink")] = n.sinkName;
        m[QStringLiteral("available")] = n.connected();
        m[QStringLiteral("vr_related")] = vrApp;
        const bool r = appSelected(rec, n);
        const bool s = appSelected(stream, n);
        m[QStringLiteral("recording_included")] = r;
        m[QStringLiteral("streaming_included")] = s;
        m[QStringLiteral("recording_routing")] = roleLabel(r, s, n.connected());
        m[QStringLiteral("streaming_routing")] = s ? QStringLiteral("Included") : QStringLiteral("Excluded");
        out.append(m);
    }
    for (const VrAppInfo &a : st.apps) {
        bool hasStream = false;
        for (const AudioNodeInfo &n : m_audio.apps()) {
            if (audioAppMatchesSingle(n, a))
                hasStream = true;
        }
        if (hasStream)
            continue;
        QVariantMap m;
        m[QStringLiteral("id")] = QStringLiteral("game:%1:%2").arg(a.pid).arg(a.name);
        m[QStringLiteral("kind")] = QStringLiteral("application");
        m[QStringLiteral("role")] = QStringLiteral("vr_game_audio");
        m[QStringLiteral("name")] = a.name;
        m[QStringLiteral("node")] = QString();
        m[QStringLiteral("app_name")] = a.name;
        m[QStringLiteral("pid")] = a.pid;
        m[QStringLiteral("available")] = false;
        m[QStringLiteral("vr_related")] = true;
        const bool r = m_settings.vr.enabled && m_settings.vr.gameAudioRecording;
        const bool s = m_settings.vr.enabled && m_settings.vr.gameAudioStreaming;
        m[QStringLiteral("recording_included")] = r;
        m[QStringLiteral("streaming_included")] = s;
        m[QStringLiteral("recording_routing")] = roleLabel(r, s, false);
        m[QStringLiteral("streaming_routing")] = s ? QStringLiteral("Included (no stream yet)")
                                                   : QStringLiteral("Excluded");
        m[QStringLiteral("note")] = QStringLiteral("Running VR application has no PipeWire audio stream yet.");
        out.append(m);
    }
    Q_UNUSED(hasVrAppStream);
    return out;
}

QVariantMap AppController::vrAudioSettingsMap() const
{
    const AudioProfile rec = effectiveAudioProfile(m_settings.recordingAudio, true);
    const AudioProfile stream = effectiveAudioProfile(m_settings.streamingAudio, false);
    const VrStatus &st = m_vrManager.status();
    QVariantMap m;
    m[QStringLiteral("enabled")] = m_settings.vr.enabled;
    m[QStringLiteral("routing_active")] =
        m_settings.vr.enabled && (vrModeActive() || st.active);
    m[QStringLiteral("game_audio_recording")] = m_settings.vr.gameAudioRecording;
    m[QStringLiteral("game_audio_streaming")] = m_settings.vr.gameAudioStreaming;
    m[QStringLiteral("headset_mic_recording")] = m_settings.vr.headsetMicRecording;
    m[QStringLiteral("headset_mic_streaming")] = m_settings.vr.headsetMicStreaming;
    m[QStringLiteral("virtual_speaker_recording")] = m_settings.vr.virtualSpeakerRecording;
    m[QStringLiteral("virtual_speaker_streaming")] = m_settings.vr.virtualSpeakerStreaming;
    auto summary = [](const AudioProfile &p) {
        QVariantMap o;
        o[QStringLiteral("mic_enabled")] = p.micEnabled;
        o[QStringLiteral("mic_node")] = p.micNode;
        o[QStringLiteral("mic_label")] = p.micLabel;
        o[QStringLiteral("extra_mics")] = p.extraMics;
        o[QStringLiteral("desktop_enabled")] = p.desktopEnabled;
        o[QStringLiteral("desktop_sink")] = p.desktopSink;
        o[QStringLiteral("apps_enabled")] = p.appsEnabled;
        o[QStringLiteral("app_mode")] = appRoutingModeName(p.appMode);
        o[QStringLiteral("apps_follow_default")] = p.appsFollowDefault;
        o[QStringLiteral("audio_codec")] = p.audioCodec;
        o[QStringLiteral("audio_bitrate_kbps")] = p.audioBitrateKbps;
        return o;
    };
    m[QStringLiteral("recording_effective")] = summary(rec);
    m[QStringLiteral("streaming_effective")] = summary(stream);
    m[QStringLiteral("devices")] = vrAudioDevices();
    m[QStringLiteral("double_capture_guard")] =
        QStringLiteral("When application streams feed the selected sink, the mixer uses those "
                       "streams instead of the sink monitor for that mix, so audio is not counted "
                       "twice through both the game stream and the WiVRn virtual speaker.");
    QStringList warnings;
    if (m_settings.vr.enabled) {
        bool hasVrMic = false;
        bool hasVrSink = false;
        for (const AudioNodeInfo &n : m_audio.sources())
            hasVrMic = hasVrMic || isVrAudioNode(n);
        for (const AudioNodeInfo &n : m_audio.sinks())
            hasVrSink = hasVrSink || isVrAudioNode(n);
        if (m_settings.vr.headsetMicRecording || m_settings.vr.headsetMicStreaming) {
            if (!hasVrMic)
                warnings << QStringLiteral("Headset microphone is enabled, but no WiVRn/Monado microphone node is present.");
        }
        if ((m_settings.vr.virtualSpeakerRecording || m_settings.vr.virtualSpeakerStreaming)
            && !hasVrSink) {
            warnings << QStringLiteral("WiVRn virtual speaker is enabled, but no WiVRn/Monado sink is present.");
        }
    }
    m[QStringLiteral("warnings")] = warnings;
    return m;
}

// ---------------------------------------------------------- source assessment --

QVariantMap AppController::vrSourceAssessment(const SourceSettings &source,
                                               const VideoSettings &video) const
{
    const VrStatus &st = m_vrManager.status();
    const VrSettings &vr = m_settings.vr;
    int srcW = 0;
    int srcH = 0;
    bool srcKnown = false;
    bool available = true;
    QString reason;
    bool windowFound = false;
    VrWindowInfo win;
    if (source.kind == CaptureKind::VrMirror) {
        if (selectedWindow(st, vr.windowId, &win)) {
            windowFound = true;
            if (win.width > 0 && win.height > 0) {
                srcW = win.width;
                srcH = win.height;
                srcKnown = true;
            }
            if (win.minimized) {
                available = false;
                reason = QStringLiteral("The VR mirror window is minimized.");
            }
        } else if (vr.windowId.isEmpty() && st.active) {
            const VrWindowInfo primary = m_vrManager.primaryMirrorWindow();
            if (!primary.id.isEmpty()) {
                win = primary;
                windowFound = true;
                if (primary.width > 0 && primary.height > 0) {
                    srcW = primary.width;
                    srcH = primary.height;
                    srcKnown = true;
                }
            }
        }
        if (!srcKnown && vr.sourceWidth > 0 && vr.sourceHeight > 0) {
            srcW = vr.sourceWidth;
            srcH = vr.sourceHeight;
            srcKnown = true;
        }
        if (!vr.windowId.isEmpty() && !windowFound) {
            available = false;
            reason = QStringLiteral("The selected VR mirror window is not present. Waiting for it to reappear.");
        } else if (!windowFound && source.restoreToken.isEmpty() && !st.active) {
            available = false;
            reason = QStringLiteral("No VR session or mirror window is detected. Connect the headset and start a VR game.");
        }
    } else if (source.kind == CaptureKind::Window) {
        if (!vr.windowId.isEmpty() && selectedWindow(st, vr.windowId, &win)) {
            windowFound = true;
            if (win.width > 0 && win.height > 0) {
                srcW = win.width;
                srcH = win.height;
                srcKnown = true;
            }
            if (win.minimized) {
                available = false;
                reason = QStringLiteral("The selected window is minimized.");
            }
        } else if (source.restoreToken.isEmpty()) {
            available = false;
            reason = QStringLiteral("The selected window is not present.");
        }
    } else if (source.kind == CaptureKind::Desktop) {
        if (QScreen *screen = QGuiApplication::primaryScreen()) {
            srcW = screen->geometry().width();
            srcH = screen->geometry().height();
            srcKnown = true;
        }
    } else if (source.kind == CaptureKind::TestPattern) {
        srcW = std::max(video.width, m_settings.streamingVideo.width);
        srcH = std::max(video.height, m_settings.streamingVideo.height);
        srcKnown = true;
    }

    const int outW = video.width;
    const int outH = video.height;
    double effW = srcW;
    double effH = srcH;
    bool cropped = false;
    if (srcKnown && effW > 0.0 && effH > 0.0) {
        const int cropX = std::clamp(vr.video.cropLeft, 0, 45) + std::clamp(vr.video.cropRight, 0, 45);
        const int cropY = std::clamp(vr.video.cropTop, 0, 45) + std::clamp(vr.video.cropBottom, 0, 45);
        const int cX = std::clamp(video.cropLeft, 0, 45) + std::clamp(video.cropRight, 0, 45);
        const int cY = std::clamp(video.cropTop, 0, 45) + std::clamp(video.cropBottom, 0, 45);
        Q_UNUSED(cropX);
        Q_UNUSED(cropY);
        if (cX > 0)
            effW *= 1.0 - double(cX) / 100.0;
        if (cY > 0)
            effH *= 1.0 - double(cY) / 100.0;
        cropped = cX > 0 || cY > 0;
        if (video.aspectRatio != QStringLiteral("source")) {
            const QStringList parts = video.aspectRatio.split(QLatin1Char(':'));
            if (parts.size() == 2) {
                const double rw = parts[0].toDouble();
                const double rh = parts[1].toDouble();
                if (rw > 0.0 && rh > 0.0 && effH > 0.0) {
                    const double target = rw / rh;
                    const double current = effW / effH;
                    if (current > target)
                        effW = effH * target;
                    else if (current < target)
                        effH = effW / target;
                    cropped = true;
                }
            }
        }
    }
    double upscaleFactor = 1.0;
    bool upscaling = false;
    bool downscaling = false;
    if (srcKnown && effW > 0.0 && effH > 0.0) {
        upscaleFactor = std::max(double(outW) / effW, double(outH) / effH);
        upscaling = upscaleFactor > 1.02;
        downscaling = upscaleFactor < 0.98;
    }
    QStringList warnings;
    if (srcKnown && upscaling) {
        warnings << QStringLiteral("Upscaling: output %1x%2 from source %3x%4 (about %5x). "
                                   "This adds no native detail from the VR scene.")
                        .arg(outW).arg(outH).arg(int(std::lround(effW))).arg(int(std::lround(effH)))
                        .arg(upscaleFactor, 0, 'f', 2);
    } else if (!srcKnown && available) {
        warnings << QStringLiteral("Source resolution is not known yet; upscaling cannot be verified. "
                                   "Select the mirror window or refresh VR sources.");
    }
    if (source.kind == CaptureKind::TestPattern) {
        warnings << QStringLiteral("Test pattern is synthetic. It verifies the encode and streaming "
                                   "pipeline but not real mirror image quality.");
    }
    const double refresh = st.wivrnInfo.preferredRefreshRate;
    if (refresh > 0.5 && video.fps > refresh + 0.5) {
        warnings << QStringLiteral("Headset refresh is %1 Hz, which is not recording FPS. "
                                   "Requesting %2 FPS may repeat frames.")
                        .arg(refresh, 0, 'f', 0).arg(video.fps);
    }
    if (m_capture.running() && m_capture.capturedFps() > 1.0
        && video.fps > m_capture.capturedFps() + 3.0) {
        warnings << QStringLiteral("Capture is measuring %1 FPS, below the requested %2 FPS; "
                                   "the encoder will repeat frames.")
                        .arg(m_capture.capturedFps(), 0, 'f', 1).arg(video.fps);
    }
    if (outW > 4096 && video.codec == Codec::H264) {
        warnings << QStringLiteral("H.264 hardware encoders may not support widths above 4096 pixels.");
    }
    if (cropped) {
        warnings << QStringLiteral("Source crop or aspect ratio trims the mirror before scaling; "
                                   "the output resolution is unchanged.");
    }
    if (source.kind == CaptureKind::VrMirror && source.restoreToken.isEmpty() && !windowFound
        && st.active && available) {
        warnings << QStringLiteral("No portal window grant is stored yet. First capture opens the "
                                   "system screen-sharing picker so you can choose the mirror window once.");
    }

    QVariantMap m;
    m[QStringLiteral("available")] = available;
    m[QStringLiteral("status")] = available ? QStringLiteral("available") : QStringLiteral("unavailable");
    m[QStringLiteral("reason")] = reason;
    m[QStringLiteral("kind")] = captureKindKey(source.kind);
    m[QStringLiteral("label")] = source.label.isEmpty() ? QStringLiteral("VR mirror") : source.label;
    m[QStringLiteral("source_known")] = srcKnown;
    m[QStringLiteral("source_width")] = srcW;
    m[QStringLiteral("source_height")] = srcH;
    m[QStringLiteral("source_resolution")] = srcKnown
        ? QStringLiteral("%1x%2").arg(srcW).arg(srcH) : QString();
    m[QStringLiteral("effective_source_width")] = srcKnown ? int(std::lround(effW)) : 0;
    m[QStringLiteral("effective_source_height")] = srcKnown ? int(std::lround(effH)) : 0;
    m[QStringLiteral("output_width")] = outW;
    m[QStringLiteral("output_height")] = outH;
    m[QStringLiteral("output_resolution")] = QStringLiteral("%1x%2").arg(outW).arg(outH);
    m[QStringLiteral("upscaling")] = upscaling;
    m[QStringLiteral("upscale_factor")] = upscaleFactor;
    m[QStringLiteral("downscaling")] = downscaling;
    m[QStringLiteral("native_detail")] = srcKnown && !upscaling;
    m[QStringLiteral("cropped")] = cropped;
    m[QStringLiteral("requested_fps")] = video.fps;
    m[QStringLiteral("headset_refresh_rate")] = refresh;
    m[QStringLiteral("warnings")] = warnings;
    return m;
}

QVariantMap AppController::vrCaptureInfoMap() const
{
    const VrStatus &st = m_vrManager.status();
    const SourceSettings source = activeSource();
    const VideoSettings &recVideo = activeRecordingVideo();
    const QVariantMap assessment = vrSourceAssessment(source, recVideo);
    const QSize captured = m_capture.capturedSize();
    QVariantMap m;
    m[QStringLiteral("active")] = m_capture.running();
    m[QStringLiteral("starting")] = m_capture.busy();
    m[QStringLiteral("vr_mode")] = vrModeActive();
    m[QStringLiteral("capture_mode")] = m_settings.vr.captureMode;
    m[QStringLiteral("source")] = assessment;
    m[QStringLiteral("captured_width")] = captured.isValid() ? captured.width() : 0;
    m[QStringLiteral("captured_height")] = captured.isValid() ? captured.height() : 0;
    m[QStringLiteral("captured_resolution")] = captured.isValid()
        ? QStringLiteral("%1x%2").arg(captured.width()).arg(captured.height()) : QString();
    m[QStringLiteral("captured_fps")] = m_capture.capturedFps();
    m[QStringLiteral("frames_captured")] = double(m_capture.framesCaptured());
    m[QStringLiteral("capture_latency_ms")] = m_capture.captureLatencyMs();
    m[QStringLiteral("requested_width")] = m_captureRequestedWidth;
    m[QStringLiteral("requested_height")] = m_captureRequestedHeight;
    m[QStringLiteral("requested_fps")] = m_captureRequestedFps;
    m[QStringLiteral("recording_active")] = m_recorder != nullptr;
    m[QStringLiteral("streaming_active")] = m_streamer != nullptr;
    m[QStringLiteral("recording_output")] = QVariantMap{
        {QStringLiteral("width"), recVideo.width}, {QStringLiteral("height"), recVideo.height},
        {QStringLiteral("fps"), recVideo.fps}, {QStringLiteral("codec"), codecName(recVideo.codec)}};
    m[QStringLiteral("streaming_output")] = QVariantMap{
        {QStringLiteral("width"), m_settings.streamingVideo.width},
        {QStringLiteral("height"), m_settings.streamingVideo.height},
        {QStringLiteral("fps"), m_settings.streamingVideo.fps},
        {QStringLiteral("codec"), codecName(m_settings.streamingVideo.codec)}};
    m[QStringLiteral("overlay_excluded")] = m_settings.overlay.hideFromCapture;
    m[QStringLiteral("overlay_note")] =
        QStringLiteral("The desktop overlay is hidden from capture by the KWin rule when hide from "
                       "capture is enabled. It does not appear inside the headset; an in-headset "
                       "overlay is a separate OpenXR feature and is not implemented.");
    m[QStringLiteral("in_headset_overlay_supported")] = false;
    m[QStringLiteral("recovery")] = QVariantMap{
        {QStringLiteral("capture_lost"), m_vrCaptureLost},
        {QStringLiteral("resume_recording"), m_vrResumeRecording},
        {QStringLiteral("resume_streaming"), m_vrResumeStreaming},
        {QStringLiteral("mirror_missing"), m_vrMirrorMissing},
        {QStringLiteral("auto_recover"), m_settings.vr.autoRecoverCapture}};
    m[QStringLiteral("warnings")] = assessment.value(QStringLiteral("warnings"));
    if (m_vrCaptureLost)
        m[QStringLiteral("note")] = QStringLiteral("Capture was lost and is waiting for the VR mirror to return.");
    else if (!st.active && source.kind == CaptureKind::VrMirror && !m_capture.running())
        m[QStringLiteral("note")] = QStringLiteral("No active VR session. Mirror capture starts after a VR app or the test pattern is selected.");
    return m;
}

QVariantMap AppController::vrPerformanceMap() const
{
    const VrStatus &st = m_vrManager.status();
    const MediaSession::Stats rec = recordingStats();
    const MediaSession::Stats stream = streamStats();
    const VideoSettings &v = activeRecordingVideo();
    const double captureFps = m_capture.capturedFps();
    const double refresh = st.wivrnInfo.preferredRefreshRate;
    QVariantMap appFps;
    appFps[QStringLiteral("available")] = st.appFpsAvailable && st.appFps > 0.0;
    appFps[QStringLiteral("value")] = st.appFpsAvailable ? st.appFps : 0.0;
    appFps[QStringLiteral("source")] = st.simulated ? QStringLiteral("test_state") : QStringLiteral("unavailable");
    appFps[QStringLiteral("note")] = (st.appFpsAvailable && st.appFps > 0.0)
        ? (st.simulated ? QStringLiteral("VR application render FPS from the test state.")
                        : QStringLiteral("VR application render FPS reported by the runtime."))
        : QStringLiteral("WiVRn/Monado and the OpenXR loader do not expose VR application FPS to external processes. "
                          "This value is unavailable and is never estimated from headset refresh or recording FPS.");
    QVariantMap m;
    m[QStringLiteral("vr_application_fps")] = appFps;
    m[QStringLiteral("headset_refresh_rate")] = refresh;
    m[QStringLiteral("headset_refresh_note")] =
        QStringLiteral("Headset refresh rate is reported by the VR runtime and is never used as recording or capture FPS.");
    m[QStringLiteral("vr_capture_fps")] = captureFps;
    m[QStringLiteral("recording_fps")] = rec.running ? rec.fps : 0.0;
    m[QStringLiteral("streaming_fps")] = stream.running ? stream.fps : 0.0;
    m[QStringLiteral("requested_recording_fps")] = v.fps;
    m[QStringLiteral("requested_stream_fps")] = m_settings.streamingVideo.fps;
    m[QStringLiteral("recording_active")] = m_recorder != nullptr;
    m[QStringLiteral("streaming_active")] = m_streamer != nullptr;
    m[QStringLiteral("dropped_capture_frames")] = std::max(rec.droppedFrames, stream.captureDroppedFrames);
    m[QStringLiteral("recording_dropped_frames")] = rec.droppedFrames;
    m[QStringLiteral("streaming_dropped_frames")] = stream.droppedFrames;
    m[QStringLiteral("recording_encoder_lag_frames")] = rec.encoderLagFrames;
    m[QStringLiteral("streaming_encoder_lag_frames")] = stream.encoderLagFrames;
    m[QStringLiteral("encoder_lag_frames")] = std::max(rec.encoderLagFrames, stream.encoderLagFrames);
    m[QStringLiteral("recording_encode_ms")] = rec.encodeMs;
    m[QStringLiteral("streaming_encode_ms")] = stream.encodeMs;
    m[QStringLiteral("gpu_percent")] = m_monitor.gpuPercent();
    m[QStringLiteral("gpu_encoder_percent")] = m_monitor.gpuEncoderPercent();
    m[QStringLiteral("gpu_memory_used_mb")] = m_monitor.gpuMemoryUsedMb();
    m[QStringLiteral("gpu_memory_total_mb")] = m_monitor.gpuMemoryTotalMb();
    m[QStringLiteral("gpu_available")] = m_monitor.gpuAvailable();
    m[QStringLiteral("cpu_percent")] = m_monitor.cpuPercent();
    m[QStringLiteral("memory_percent")] = m_monitor.memoryPercent();
    m[QStringLiteral("capture_latency_ms")] = m_capture.captureLatencyMs();
    m[QStringLiteral("frames_captured")] = double(m_capture.framesCaptured());
    m[QStringLiteral("capture_running")] = m_capture.running();
    m[QStringLiteral("updated")] = QDateTime::currentDateTime().toString(Qt::ISODate);

    QStringList warnings;
    if (m_capture.running() && captureFps > 1.0) {
        if (v.fps > captureFps + 3.0)
            warnings << QStringLiteral("VR capture is %1 FPS but recording requests %2 FPS; the recorder may repeat frames.")
                            .arg(captureFps, 0, 'f', 1).arg(v.fps);
        if (m_settings.streamingVideo.fps > captureFps + 3.0)
            warnings << QStringLiteral("VR capture is %1 FPS but streaming requests %2 FPS.")
                            .arg(captureFps, 0, 'f', 1).arg(m_settings.streamingVideo.fps);
    }
    if (refresh > 0.5 && v.fps > refresh + 0.5)
        warnings << QStringLiteral("Recording requests %1 FPS above the %2 Hz headset refresh; "
                                   "a VR game usually renders at or below the headset refresh.")
                        .arg(v.fps).arg(refresh, 0, 'f', 0);
    if (std::max(rec.droppedFrames, stream.captureDroppedFrames) > 0)
        warnings << QStringLiteral("%1 capture frame(s) dropped.")
                        .arg(std::max(rec.droppedFrames, stream.captureDroppedFrames));
    if (std::max(rec.encoderLagFrames, stream.encoderLagFrames) > 5)
        warnings << QStringLiteral("Encoder lag is %1 frames; lower the recording bitrate or resolution.")
                        .arg(std::max(rec.encoderLagFrames, stream.encoderLagFrames));
    if (m_monitor.gpuAvailable() && m_monitor.gpuPercent() >= 90)
        warnings << QStringLiteral("GPU utilization is %1%, close to the limit. VR frame pacing can suffer.")
                        .arg(m_monitor.gpuPercent());
    if (m_monitor.gpuAvailable() && m_monitor.gpuEncoderPercent() >= 90)
        warnings << QStringLiteral("GPU encoder utilization is %1%; recording or streaming may drop frames.")
                        .arg(m_monitor.gpuEncoderPercent());
    if (m_monitor.cpuPercent() >= 90.0)
        warnings << QStringLiteral("CPU utilization is %1%.").arg(m_monitor.cpuPercent(), 0, 'f', 0);
    m[QStringLiteral("warnings")] = warnings;
    return m;
}

} // namespace nb
