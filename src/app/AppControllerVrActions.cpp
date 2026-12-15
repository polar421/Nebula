// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 6 VR actions: source selection, capture/recovery, profile management,
// audio routing updates and state transitions.
#include "app/AppController.h"

#include <QDateTime>
#include <QFileInfo>
#include <QSet>
#include <QTimer>

#include <algorithm>

namespace nb {
namespace {

QString defaultVrLabel(CaptureKind kind)
{
    switch (kind) {
    case CaptureKind::Desktop: return QStringLiteral("Entire desktop");
    case CaptureKind::Window: return QStringLiteral("Application window");
    case CaptureKind::PipeWireNode: return QStringLiteral("PipeWire node");
    case CaptureKind::VrMirror: return QStringLiteral("VR mirror window");
    case CaptureKind::TestPattern: return QStringLiteral("Test pattern");
    }
    return QStringLiteral("VR mirror window");
}

bool findWindowById(const VrStatus &st, const QString &id, VrWindowInfo *out)
{
    if (id.isEmpty())
        return false;
    for (const VrWindowInfo &w : st.windows) {
        if (w.id == id) {
            if (out)
                *out = w;
            return true;
        }
    }
    return false;
}

// Look up the selected window by ID. If it vanished and KWin assigned a new
// ID to the same mirror window (same class/PID/caption), return that window and
// set remapped so the caller can store the new ID.
bool findMirrorWindow(const VrStatus &st, const VrSettings &vr, VrWindowInfo *out,
                      bool *remapped)
{
    if (remapped)
        *remapped = false;
    if (!vr.windowId.isEmpty()) {
        VrWindowInfo byId;
        if (findWindowById(st, vr.windowId, &byId)) {
            if (out)
                *out = byId;
            return !byId.minimized;
        }
    }
    for (const VrWindowInfo &w : st.windows) {
        if (w.minimized)
            continue;
        const bool sameClass = !vr.windowClass.isEmpty()
                               && w.resourceClass.compare(vr.windowClass, Qt::CaseInsensitive) == 0;
        const bool samePid = vr.windowPid > 0 && w.pid == vr.windowPid;
        const bool sameCaption = !vr.mirror.label.isEmpty()
                                 && (w.caption.compare(vr.mirror.label, Qt::CaseInsensitive) == 0
                                     || w.appName.compare(vr.mirror.label, Qt::CaseInsensitive) == 0);
        const bool match = (sameClass && (samePid || sameCaption))
                           || (samePid && sameCaption)
                           || (vr.windowClass.isEmpty() && vr.windowPid <= 0 && sameCaption);
        if (match) {
            if (out)
                *out = w;
            if (remapped)
                *remapped = true;
            return true;
        }
    }
    return false;
}

void adoptMirrorWindow(AppSettings &s, const VrWindowInfo &w)
{
    s.vr.windowId = w.id;
    s.vr.windowClass = w.resourceClass;
    s.vr.windowPid = w.pid;
    s.vr.sourceWidth = w.width;
    s.vr.sourceHeight = w.height;
}

bool variantBool(const QVariant &v)
{
    if (v.typeId() == QMetaType::QString) {
        const QString s = v.toString().trimmed().toLower();
        return s == QStringLiteral("true") || s == QStringLiteral("1")
               || s == QStringLiteral("yes") || s == QStringLiteral("on");
    }
    return v.toBool();
}

QString slugify(const QString &name)
{
    QString out;
    bool lastDash = false;
    for (const QChar ch : name.trimmed().toLower()) {
        if (ch.isLetterOrNumber()) {
            out += ch;
            lastDash = false;
        } else if (!lastDash && !out.isEmpty()) {
            out += QLatin1Char('-');
            lastDash = true;
        }
    }
    while (out.endsWith(QLatin1Char('-')))
        out.chop(1);
    return out.isEmpty() ? QStringLiteral("custom") : out;
}

bool profileNameMatchesApp(const VrProfile &p, const QStringList &names)
{
    if (p.application.trimmed().isEmpty())
        return false;
    const QString rule = p.application.trimmed().toLower();
    for (const QString &name : names) {
        const QString n = name.trimmed().toLower();
        if (n.size() < 2)
            continue;
        if (rule == n || n.contains(rule) || rule.contains(n))
            return true;
    }
    return false;
}

} // namespace

// --------------------------------------------------------------- audio edits --

bool AppController::applyVrAudioSettings(const QVariantMap &patch, QString *error)
{
    AppSettings s = m_settings;
    bool changed = false;
    bool recognized = false;
    auto readBool = [&](const char *key, bool &field) {
        const QString k = QString::fromLatin1(key);
        if (!patch.contains(k))
            return;
        recognized = true;
        const bool v = variantBool(patch.value(k));
        if (field != v) {
            field = v;
            changed = true;
        }
    };
    readBool("game_audio_recording", s.vr.gameAudioRecording);
    readBool("game_audio_streaming", s.vr.gameAudioStreaming);
    readBool("headset_mic_recording", s.vr.headsetMicRecording);
    readBool("headset_mic_streaming", s.vr.headsetMicStreaming);
    readBool("virtual_speaker_recording", s.vr.virtualSpeakerRecording);
    readBool("virtual_speaker_streaming", s.vr.virtualSpeakerStreaming);
    readBool("enabled", s.vr.enabled);

    auto applyNames = [this, &changed](AudioProfile &p, const QStringList &names, bool enabled) {
        for (const QString &raw : names) {
            const QString name = raw.trimmed();
            if (name.isEmpty())
                continue;
            // Match a live PipeWire application stream first; fall back to a
            // stored selection or a plain application name for rules that
            // should stay valid while the application is closed.
            const AudioNodeInfo *live = nullptr;
            AudioNodeInfo found;
            for (const AudioNodeInfo &app : m_audio.apps()) {
                if (app.appName.compare(name, Qt::CaseInsensitive) == 0
                    || app.appId.compare(name, Qt::CaseInsensitive) == 0
                    || app.nodeName.compare(name, Qt::CaseInsensitive) == 0
                    || (app.processId > 0 && QString::number(app.processId) == name)) {
                    found = app;
                    live = &found;
                    break;
                }
            }
            if (live) {
                const AppSelection *existing = findAppSelection(p, live->appName, live->nodeName, live->appId);
                const double volume = existing ? existing->volume : 1.0;
                const bool wasEnabled = existing ? existing->enabled : true;
                setAppSelection(p, live->appName, live->nodeName, live->displayName(), enabled, volume,
                                live->appId, live->icon, live->processId);
                if (!existing || wasEnabled != enabled)
                    changed = true;
            } else {
                const AppSelection *existing = findAppSelection(p, name, QString(), QString());
                const double volume = existing ? existing->volume : 1.0;
                const bool wasEnabled = existing ? existing->enabled : false;
                setAppSelection(p, existing && !existing->appName.isEmpty() ? existing->appName : name,
                                existing ? existing->nodeName : QString(),
                                existing && !existing->display.isEmpty() ? existing->display : name,
                                enabled, volume, existing ? existing->appId : QString());
                if (!existing || wasEnabled != enabled)
                    changed = true;
            }
        }
    };
    auto nameList = [&patch](const char *key) {
        QStringList out;
        const QVariant v = patch.value(QString::fromLatin1(key));
        for (const QVariant &item : v.toList())
            if (!item.toString().trimmed().isEmpty())
                out << item.toString().trimmed();
        if (out.isEmpty() && v.typeId() == QMetaType::QString && !v.toString().trimmed().isEmpty())
            out << v.toString().trimmed();
        return out;
    };

    for (const char *key : {"include_recording", "exclude_recording",
                            "include_streaming", "exclude_streaming"}) {
        if (patch.contains(QString::fromLatin1(key)))
            recognized = true;
    }
    applyNames(s.recordingAudio, nameList("include_recording"), true);
    applyNames(s.recordingAudio, nameList("exclude_recording"), false);
    applyNames(s.streamingAudio, nameList("include_streaming"), true);
    applyNames(s.streamingAudio, nameList("exclude_streaming"), false);

    auto setMicNode = [&](const char *key, AudioProfile &p) {
        const QString k = QString::fromLatin1(key);
        if (!patch.contains(k))
            return true;
        recognized = true;
        const QString node = patch.value(k).toString().trimmed();
        if (node.isEmpty()) {
            if (!p.micNode.isEmpty())
                changed = true;
            p.micNode.clear();
            p.micLabel.clear();
            return true;
        }
        const AudioNodeInfo n = m_audio.findSource(node);
        if (n.nodeName.isEmpty()) {
            if (error)
                *error = QStringLiteral("Microphone node is not available: %1").arg(node);
            return false;
        }
        if (p.micNode != node) {
            p.micNode = node;
            p.micLabel = n.displayName();
            p.micEnabled = true;
            changed = true;
        }
        return true;
    };
    auto setSinkNode = [&](const char *key, AudioProfile &p) {
        const QString k = QString::fromLatin1(key);
        if (!patch.contains(k))
            return true;
        recognized = true;
        const QString node = patch.value(k).toString().trimmed();
        if (node.isEmpty()) {
            if (!p.desktopSink.isEmpty())
                changed = true;
            p.desktopSink.clear();
            return true;
        }
        const AudioNodeInfo n = m_audio.findSink(node);
        if (n.nodeName.isEmpty()) {
            if (error)
                *error = QStringLiteral("Output sink is not available: %1").arg(node);
            return false;
        }
        if (p.desktopSink != node) {
            p.desktopSink = node;
            p.desktopEnabled = true;
            changed = true;
        }
        return true;
    };
    if (!setMicNode("recording_mic_node", s.recordingAudio)
        || !setMicNode("streaming_mic_node", s.streamingAudio)
        || !setSinkNode("recording_desktop_sink", s.recordingAudio)
        || !setSinkNode("streaming_desktop_sink", s.streamingAudio)) {
        return false;
    }
    if (!recognized) {
        if (error)
            *error = QStringLiteral("No VR audio settings were provided. Valid keys include game_audio_recording, game_audio_streaming, headset_mic_recording, headset_mic_streaming, virtual_speaker_recording and virtual_speaker_streaming.");
        return false;
    }
    // Re-sending the current values is a successful no-op so callers can
    // apply a complete settings map without diffing it first.
    if (!changed)
        return true;
    applySettings(s);
    return true;
}

bool AppController::setVrAudioFlag(const QString &key, bool value)
{
    static const QHash<QString, QString> aliases{
        {QStringLiteral("gameAudioRecording"), QStringLiteral("game_audio_recording")},
        {QStringLiteral("gameAudioStreaming"), QStringLiteral("game_audio_streaming")},
        {QStringLiteral("headsetMicRecording"), QStringLiteral("headset_mic_recording")},
        {QStringLiteral("headsetMicStreaming"), QStringLiteral("headset_mic_streaming")},
        {QStringLiteral("virtualSpeakerRecording"), QStringLiteral("virtual_speaker_recording")},
        {QStringLiteral("virtualSpeakerStreaming"), QStringLiteral("virtual_speaker_streaming")},
    };
    const QString normal = aliases.value(key, key);
    QString error;
    if (!applyVrAudioSettings(QVariantMap{{normal, value}}, &error)) {
        showMessage(error.isEmpty() ? QStringLiteral("VR audio setting was not applied.") : error,
                    QStringLiteral("error"));
        return false;
    }
    return true;
}

// ------------------------------------------------------------ source changes --

bool AppController::setVrSource(const SourceSettings &source, const QString &windowId,
                                const QString &windowClass, int windowPid, int sourceWidth,
                                int sourceHeight, QString *error, bool validateAvailability)
{
    if (m_recorder || m_streamer) {
        if (error)
            *error = QStringLiteral("Stop recording and streaming before changing the VR capture source.");
        return false;
    }
    if (m_settings.vr.captureMode != QStringLiteral("mirror")) {
        if (error)
            *error = QStringLiteral("Only desktop mirror capture is supported. Direct OpenXR and stereo capture are unsupported on WiVRn/Monado.");
        return false;
    }
    const VrStatus &st = m_vrManager.status();
    VrWindowInfo win;
    const bool windowFound = findWindowById(st, windowId, &win);
    if (validateAvailability) {
        if (source.kind == CaptureKind::VrMirror) {
            if (!windowId.isEmpty()) {
                if (!windowFound) {
                    if (error)
                        *error = QStringLiteral("The selected VR mirror window is not available. Wait for the game mirror window or refresh VR sources.");
                    return false;
                }
                if (win.minimized) {
                    if (error)
                        *error = QStringLiteral("The selected VR mirror window is minimized.");
                    return false;
                }
            } else if (source.restoreToken.isEmpty() && !st.active) {
                if (error)
                    *error = QStringLiteral("No VR session or mirror window is detected. Connect the headset and start a VR game first.");
                return false;
            }
        } else if (source.kind == CaptureKind::Window) {
            if (windowId.isEmpty() || !windowFound) {
                if (error)
                    *error = QStringLiteral("The selected window is not available. Refresh VR sources and select a running window.");
                return false;
            }
            if (win.minimized) {
                if (error)
                    *error = QStringLiteral("The selected window is minimized.");
                return false;
            }
        } else if (source.kind == CaptureKind::PipeWireNode && source.pipewireNode.trimmed().isEmpty()) {
            if (error)
                *error = QStringLiteral("A PipeWire node name is required.");
            return false;
        }
    }

    const VrSettings &old = m_settings.vr;
    const bool sameKind = old.mirror.kind == source.kind;
    const bool sameWindow = old.windowId == windowId;
    const bool sameDesktop = source.kind == CaptureKind::Desktop
                             && old.mirror.label == source.label;
    QString token;
    if (source.kind == CaptureKind::TestPattern || source.kind == CaptureKind::PipeWireNode) {
        token.clear();
    } else if (!source.restoreToken.isEmpty()) {
        token = source.restoreToken;
    } else if (sameKind && sameWindow && (source.kind != CaptureKind::Desktop || sameDesktop)) {
        token = old.mirror.restoreToken;
    }

    int w = sourceWidth;
    int h = sourceHeight;
    if ((w <= 0 || h <= 0) && windowFound) {
        w = win.width;
        h = win.height;
    }
    if ((w <= 0 || h <= 0) && sameKind && sameWindow) {
        w = old.sourceWidth;
        h = old.sourceHeight;
    }

    if (m_capture.running() || m_capture.busy())
        m_capture.stop();

    AppSettings s = m_settings;
    s.vr.mirror = source;
    s.vr.mirror.kind = source.kind;
    if (s.vr.mirror.label.trimmed().isEmpty())
        s.vr.mirror.label = (!windowFound || win.caption.isEmpty()) ? defaultVrLabel(source.kind) : win.caption;
    s.vr.mirror.restoreToken = token;
    s.vr.enabled = true;
    s.vr.sourceConfigured = true;
    s.vr.captureMode = QStringLiteral("mirror");
    s.vr.windowId = windowId;
    s.vr.windowClass = windowFound ? win.resourceClass : windowClass;
    s.vr.windowPid = windowFound ? win.pid : windowPid;
    s.vr.sourceWidth = std::max(0, w);
    s.vr.sourceHeight = std::max(0, h);
    m_vrCaptureLost = false;
    m_vrResumeRecording = false;
    m_vrResumeStreaming = false;
    m_vrResumePreview = false;
    m_vrMirrorMissing = false;
    applySettings(s);
    emit captureChanged();
    emit vrStatusChanged();
    return true;
}

bool AppController::selectVrSource(const QString &id)
{
    if (m_recorder || m_streamer) {
        showMessage(QStringLiteral("Stop recording and streaming before changing the VR capture source."),
                    QStringLiteral("error"));
        return false;
    }
    const QVariantList sources = vrSources();
    QVariantMap entry;
    for (const QVariant &v : sources) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("id")).toString() == id) {
            entry = m;
            break;
        }
    }
    if (entry.isEmpty()) {
        showMessage(QStringLiteral("VR capture source was not found: %1").arg(id),
                    QStringLiteral("error"));
        return false;
    }
    const QString kind = entry.value(QStringLiteral("kind")).toString();
    if (kind == QStringLiteral("direct") || kind == QStringLiteral("stereo")) {
        const QString why = entry.value(QStringLiteral("reason")).toString();
        showMessage(why.isEmpty()
                        ? QStringLiteral("Direct OpenXR eye-buffer and stereo capture are unsupported on WiVRn/Monado.")
                        : why,
                    QStringLiteral("error"));
        return false;
    }
    SourceSettings src;
    QString windowId;
    QString windowClass;
    int pid = 0;
    int width = entry.value(QStringLiteral("width")).toInt();
    int height = entry.value(QStringLiteral("height")).toInt();
    bool valid = true;
    if (kind == QStringLiteral("mirror")) {
        src.kind = CaptureKind::VrMirror;
        windowId = entry.value(QStringLiteral("window_id")).toString();
        windowClass = entry.value(QStringLiteral("class")).toString();
        pid = entry.value(QStringLiteral("pid")).toInt();
        src.label = entry.value(QStringLiteral("caption")).toString();
        if (src.label.isEmpty())
            src.label = entry.value(QStringLiteral("name")).toString();
    } else if (kind == QStringLiteral("window")) {
        src.kind = CaptureKind::Window;
        windowId = entry.value(QStringLiteral("window_id")).toString();
        windowClass = entry.value(QStringLiteral("class")).toString();
        pid = entry.value(QStringLiteral("pid")).toInt();
        src.label = entry.value(QStringLiteral("caption")).toString();
        if (src.label.isEmpty())
            src.label = entry.value(QStringLiteral("name")).toString();
    } else if (kind == QStringLiteral("monitor")) {
        src.kind = CaptureKind::Desktop;
        src.label = entry.value(QStringLiteral("name")).toString();
        windowId.clear();
        width = 0;
        height = 0;
    } else if (kind == QStringLiteral("test")) {
        src.kind = CaptureKind::TestPattern;
        src.label = QStringLiteral("Test pattern");
        windowId.clear();
        width = 0;
        height = 0;
    } else {
        valid = false;
    }
    if (!valid) {
        showMessage(QStringLiteral("Unsupported VR capture source type: %1").arg(kind),
                    QStringLiteral("error"));
        return false;
    }
    QString error;
    const bool validateAvailability = true;
    if (!setVrSource(src, windowId, windowClass, pid, width, height, &error, validateAvailability)) {
        showMessage(error.isEmpty() ? QStringLiteral("VR capture source was not applied.") : error,
                    QStringLiteral("error"));
        return false;
    }
    showMessage(QStringLiteral("VR capture source selected: %1").arg(src.label),
                QStringLiteral("success"));
    return true;
}

void AppController::startVrCapture()
{
    if (!m_settings.vr.enabled || !vrModeActive()) {
        AppSettings s = m_settings;
        s.vr.enabled = true;
        applySettings(s);
    }
    if (!vrModeActive()) {
        showMessage(QStringLiteral("No VR capture source is ready. Connect the headset, start a VR game, "
                                   "or select the test pattern."),
                    QStringLiteral("error"));
        return;
    }
    if (!ensureCapture())
        showMessage(QStringLiteral("VR capture could not start."), QStringLiteral("error"));
}

void AppController::stopVrCapture()
{
    if (m_recorder || m_streamer) {
        showMessage(QStringLiteral("Stop VR recording and streaming before stopping VR capture."),
                    QStringLiteral("error"));
        return;
    }
    m_vrResumePreview = false;
    m_capture.stop();
    emit captureChanged();
}

void AppController::startVrRecording()
{
    if (m_recorder)
        return;
    if (!m_settings.vr.enabled || !vrModeActive()) {
        AppSettings s = m_settings;
        s.vr.enabled = true;
        applySettings(s);
    }
    if (!vrModeActive()) {
        showMessage(QStringLiteral("No VR session is active. Connect the headset and start a VR game, "
                                   "or select the diagnostic test pattern first."),
                    QStringLiteral("error"));
        return;
    }
    startRecording();
}

void AppController::startVrStreaming()
{
    if (m_streamer)
        return;
    if (!m_settings.vr.enabled || !vrModeActive()) {
        AppSettings s = m_settings;
        s.vr.enabled = true;
        applySettings(s);
    }
    if (!vrModeActive()) {
        showMessage(QStringLiteral("No VR session is active. Connect the headset and start a VR game, "
                                   "or select the diagnostic test pattern first."),
                    QStringLiteral("error"));
        return;
    }
    startStreaming();
}

void AppController::stopVrRecording()
{
    if (!m_recorder && !m_pendingRecord) {
        showMessage(QStringLiteral("VR recording is not active."), QStringLiteral("info"));
        return;
    }
    stopRecording();
}

void AppController::stopVrStreaming()
{
    if (!m_streamer && !m_pendingStream && !m_streamReconnecting) {
        showMessage(QStringLiteral("VR streaming is not active."), QStringLiteral("info"));
        return;
    }
    stopStreaming();
}

// ---------------------------------------------------------- VR profile tools --

bool AppController::activateVrProfile(const QString &idOrName, QString *error)
{
    if (m_recorder || m_streamer) {
        if (error)
            *error = QStringLiteral("Stop recording and streaming before switching VR profiles.");
        return false;
    }
    const VrProfile *p = findVrProfile(m_settings.vr.profiles, idOrName);
    if (!p) {
        if (error)
            *error = QStringLiteral("VR profile was not found: %1").arg(idOrName);
        return false;
    }
    if (p->captureMode != QStringLiteral("mirror")) {
        if (error)
            *error = QStringLiteral("This profile uses direct or stereo capture, which is unsupported on WiVRn/Monado. Use desktop mirror capture instead.");
        return false;
    }
    AppSettings s = m_settings;
    if (p->hasSource && p->source.kind != CaptureKind::VrMirror) {
        s.vr.mirror = p->source;
        s.vr.mirror.restoreToken.clear();
        s.vr.windowId.clear();
        s.vr.windowClass.clear();
        s.vr.windowPid = 0;
        s.vr.sourceWidth = 0;
        s.vr.sourceHeight = 0;
        s.vr.sourceConfigured = true;
    } else if (p->hasSource) {
        // A mirror profile refers to the current game mirror; keep the portal
        // grant and window metadata that belong to it.
        s.vr.sourceConfigured = true;
        s.vr.mirror.kind = CaptureKind::VrMirror;
        if (s.vr.mirror.label.trimmed().isEmpty())
            s.vr.mirror.label = p->source.label.isEmpty() ? QStringLiteral("VR mirror window")
                                                          : p->source.label;
    }
    s.vr.video = p->video;
    s.vr.profileName = p->name;
    s.vr.activeProfileId = p->id;
    s.vr.captureMode = QStringLiteral("mirror");
    applySettings(s);
    return true;
}

bool AppController::saveVrProfile(const QString &name, const QString &application, QString *error,
                                  bool replaceApplication)
{
    const QString cleanName = name.trimmed();
    if (cleanName.isEmpty()) {
        if (error)
            *error = QStringLiteral("A VR profile name is required.");
        return false;
    }
    if (findVrProfile({}, cleanName) != nullptr) {
        if (error)
            *error = QStringLiteral("Built-in VR profile names are reserved. Choose a new name.");
        return false;
    }
    AppSettings s = m_settings;
    QVector<VrProfile> custom = s.vr.profiles;
    int index = -1;
    for (int i = 0; i < custom.size(); ++i) {
        if (custom[i].name.compare(cleanName, Qt::CaseInsensitive) == 0) {
            index = i;
            break;
        }
    }
    VrProfile p;
    if (index >= 0) {
        p = custom[index];
    } else {
        const QString base = QStringLiteral("vr-custom-") + slugify(cleanName);
        QString candidate = base;
        int n = 2;
        while (findVrProfile(custom, candidate) != nullptr) {
            candidate = base + QLatin1Char('-') + QString::number(n);
            ++n;
        }
        p.id = candidate;
        p.builtin = false;
    }
    if (!application.trimmed().isEmpty() || replaceApplication || index < 0)
        p.application = application.trimmed();
    p.name = cleanName;
    p.note = index >= 0 ? QStringLiteral("User-saved VR profile.")
                        : QStringLiteral("Saved from the current VR settings.");
    p.video = s.vr.video;
    p.source = s.vr.mirror;
    p.source.restoreToken.clear();
    p.hasSource = s.vr.sourceConfigured || !s.vr.mirror.restoreToken.isEmpty();
    p.captureMode = QStringLiteral("mirror");
    if (index >= 0)
        custom[index] = p;
    else
        custom.append(p);
    s.vr.profiles = custom;
    applySettings(s);
    return true;
}

bool AppController::deleteVrProfile(const QString &idOrName, QString *error)
{
    const QString key = idOrName.trimmed();
    AppSettings s = m_settings;
    int index = -1;
    for (int i = 0; i < s.vr.profiles.size(); ++i) {
        const VrProfile &p = s.vr.profiles[i];
        if (p.id.compare(key, Qt::CaseInsensitive) == 0
            || p.name.compare(key, Qt::CaseInsensitive) == 0) {
            index = i;
            break;
        }
    }
    if (index < 0) {
        if (findVrProfile({}, key) != nullptr) {
            if (error)
                *error = QStringLiteral("Built-in VR profiles cannot be deleted.");
        } else if (error) {
            *error = QStringLiteral("User VR profile was not found: %1").arg(key);
        }
        return false;
    }
    const VrProfile removed = s.vr.profiles.takeAt(index);
    const bool wasActive = s.vr.activeProfileId.compare(removed.id, Qt::CaseInsensitive) == 0
                           || s.vr.profileName.compare(removed.name, Qt::CaseInsensitive) == 0;
    if (wasActive) {
        const VrProfile *def = findVrProfile({}, QStringLiteral("vr-1440p60-hevc"));
        s.vr.activeProfileId = QStringLiteral("vr-1440p60-hevc");
        if (def) {
            s.vr.profileName = def->name;
            s.vr.video = def->video;
        }
    }
    applySettings(s);
    return true;
}

bool AppController::activateVrProfileById(const QString &id)
{
    QString error;
    if (!activateVrProfile(id, &error)) {
        showMessage(error.isEmpty() ? QStringLiteral("VR profile could not be activated.") : error,
                    QStringLiteral("error"));
        return false;
    }
    showMessage(QStringLiteral("VR profile activated: %1").arg(m_settings.vr.profileName),
                QStringLiteral("success"));
    return true;
}

bool AppController::saveCurrentVrProfile(const QString &name, const QString &application)
{
    QString error;
    if (!saveVrProfile(name, application, &error)) {
        showMessage(error.isEmpty() ? QStringLiteral("VR profile could not be saved.") : error,
                    QStringLiteral("error"));
        return false;
    }
    showMessage(QStringLiteral("VR profile saved: %1").arg(name.trimmed()), QStringLiteral("success"));
    return true;
}

bool AppController::deleteVrProfileById(const QString &id)
{
    QString error;
    if (!deleteVrProfile(id, &error)) {
        showMessage(error.isEmpty() ? QStringLiteral("VR profile could not be deleted.") : error,
                    QStringLiteral("error"));
        return false;
    }
    showMessage(QStringLiteral("VR profile deleted."), QStringLiteral("success"));
    return true;
}

// ------------------------------------------------ detection and state changes --

void AppController::autoSelectVrMirror()
{
    if (m_settings.vr.sourceConfigured || !m_settings.vr.mirror.restoreToken.isEmpty()
        || m_settings.vr.captureMode != QStringLiteral("mirror"))
        return;
    const VrWindowInfo w = m_vrManager.primaryMirrorWindow();
    if (w.id.isEmpty() || w.minimized)
        return;
    if (m_settings.vr.windowId == w.id && m_settings.vr.mirror.kind == CaptureKind::VrMirror
        && m_settings.vr.mirror.label == (w.caption.isEmpty() ? w.appName : w.caption)
        && m_settings.vr.sourceWidth == w.width && m_settings.vr.sourceHeight == w.height)
        return;
    AppSettings s = m_settings;
    s.vr.mirror.kind = CaptureKind::VrMirror;
    s.vr.mirror.label = w.caption.isEmpty() ? w.appName : w.caption;
    s.vr.mirror.restoreToken.clear();
    s.vr.windowId = w.id;
    s.vr.windowClass = w.resourceClass;
    s.vr.windowPid = w.pid;
    s.vr.sourceWidth = w.width;
    s.vr.sourceHeight = w.height;
    applySettings(s);
}

void AppController::onVrWindowsChanged()
{
    const VrStatus &st = m_vrManager.status();
    const VrSettings vr = m_settings.vr;
    if (vr.mirror.kind == CaptureKind::VrMirror && !vr.windowId.isEmpty()
        && (vrModeActive() || m_vrMirrorMissing)) {
        VrWindowInfo w;
        bool remapped = false;
        const bool present = findMirrorWindow(st, vr, &w, &remapped);
        if (present && remapped) {
            AppSettings s = m_settings;
            adoptMirrorWindow(s, w);
            applySettings(s);
        }
        if (!present && !m_vrMirrorMissing) {
            m_vrMirrorMissing = true;
            showMessage(QStringLiteral("The VR mirror window disappeared. Waiting for it to reappear..."),
                        QStringLiteral("warning"));
            emit captureChanged();
        } else if (present && m_vrMirrorMissing) {
            m_vrMirrorMissing = false;
            showMessage(remapped ? QStringLiteral("VR mirror window reappeared with a new window ID.")
                                 : QStringLiteral("VR mirror window reappeared."),
                        QStringLiteral("info"));
            emit captureChanged();
            triggerVrRecovery();
        }
    }
    if (!vr.sourceConfigured)
        autoSelectVrMirror();
    if (m_vrCaptureLost)
        triggerVrRecovery();
    emit vrStatusChanged();
}

void AppController::onVrAppStarted(const QString &name, int pid)
{
    showMessage(QStringLiteral("VR application detected: %1").arg(name), QStringLiteral("info"));
    const VrStatus &st = m_vrManager.status();
    QStringList names{name};
    for (const VrAppInfo &a : st.apps) {
        if (a.name == name || (pid > 0 && a.pid == pid)) {
            if (!a.process.isEmpty())
                names << a.process;
            if (!a.exe.isEmpty()) {
                names << QFileInfo(a.exe).fileName() << QFileInfo(a.exe).completeBaseName();
            }
        }
    }
    const VrProfile *match = nullptr;
    for (const VrProfile &p : m_settings.vr.profiles) {
        if (profileNameMatchesApp(p, names)) {
            match = &p;
            break;
        }
    }
    if (!match) {
        for (const VrProfile &p : builtInVrProfiles()) {
            if (profileNameMatchesApp(p, names)) {
                match = &p;
                break;
            }
        }
    }
    if (match && !m_recorder && !m_streamer) {
        const QString matchedId = match->id;
        const QString matchedName = match->name;
        if (activateVrProfile(matchedId, nullptr))
            showMessage(QStringLiteral("Applied VR profile '%1' for %2").arg(matchedName, name),
                        QStringLiteral("info"));
    }
    m_vrLastAppName = name;
    if (!m_settings.vr.sourceConfigured)
        autoSelectVrMirror();
    if (m_vrCaptureLost)
        triggerVrRecovery();
    emit vrStatusChanged();
}

void AppController::onVrAppStopped(const QString &name, int pid)
{
    Q_UNUSED(pid);
    showMessage(QStringLiteral("VR application closed: %1").arg(name), QStringLiteral("info"));
    if (m_vrLastAppName == name)
        m_vrLastAppName.clear();
    const VrStatus &st = m_vrManager.status();
    if (vrModeActive() && m_settings.vr.stopOnSessionEnd && st.apps.isEmpty()) {
        stopVrOutputs(QStringLiteral("VR application closed"));
    } else {
        if (!m_settings.vr.sourceConfigured)
            autoSelectVrMirror();
        if (m_vrCaptureLost)
            triggerVrRecovery();
    }
    emit vrStatusChanged();
}

void AppController::onVrHeadsetChanged(bool connected)
{
    const VrStatus &st = m_vrManager.status();
    if (connected) {
        const QString label = st.wivrnInfo.headsetName.isEmpty() ? st.wivrnInfo.systemName
                                                                 : st.wivrnInfo.headsetName;
        showMessage(label.isEmpty() ? QStringLiteral("VR headset connected.")
                                    : QStringLiteral("VR headset connected: %1").arg(label),
                    QStringLiteral("success"));
    } else {
        if (vrModeActive() && m_settings.vr.stopOnSessionEnd) {
            stopVrOutputs(QStringLiteral("VR headset disconnected"));
        } else {
            m_vrCaptureLost = false;
            m_vrResumeRecording = false;
            m_vrResumeStreaming = false;
            m_vrResumePreview = false;
            showMessage(QStringLiteral("VR headset disconnected."), QStringLiteral("warning"));
        }
    }
    emit vrStatusChanged();
}

void AppController::onVrSessionChanged(bool running)
{
    if (running) {
        showMessage(QStringLiteral("VR session started."), QStringLiteral("info"));
    } else {
        if (vrModeActive() && m_settings.vr.stopOnSessionEnd) {
            stopVrOutputs(QStringLiteral("VR session ended"));
        } else {
            showMessage(QStringLiteral("VR session ended."), QStringLiteral("info"));
        }
    }
    emit vrStatusChanged();
}

void AppController::stopVrOutputs(const QString &reason)
{
    const bool hadRecording = m_recorder || m_pendingRecord;
    const bool hadStreaming = m_streamer || m_pendingStream || m_streamReconnecting;
    const bool hadCapture = m_capture.running() || m_capture.busy();
    m_vrCaptureLost = false;
    m_vrResumeRecording = false;
    m_vrResumeStreaming = false;
    m_vrResumePreview = false;
    m_pendingRecord = false;
    m_pendingStream = false;
    if (m_recorder)
        stopRecording();
    if (m_streamer || hadStreaming)
        stopStreaming();
    QTimer::singleShot(350, this, [this]() {
        if (!m_recorder && !m_streamer)
            m_capture.stop();
        emit captureChanged();
    });
    QStringList actions;
    if (hadRecording)
        actions << QStringLiteral("VR recording stopped");
    if (hadStreaming)
        actions << QStringLiteral("VR streaming stopped");
    if (hadCapture && !hadRecording && !hadStreaming)
        actions << QStringLiteral("VR capture stopped");
    if (!actions.isEmpty())
        showMessage(reason + QStringLiteral(" — ") + actions.join(QStringLiteral(", ")) + QStringLiteral("."),
                    QStringLiteral("warning"));
    emit captureChanged();
    emit stateChanged();
    emit vrStatusChanged();
}

void AppController::triggerVrRecovery()
{
    if (!m_vrCaptureLost || !m_settings.vr.autoRecoverCapture || !vrModeActive())
        return;
    if (m_recorder || m_streamer || m_pendingRecord || m_pendingStream
        || m_capture.running() || m_capture.busy())
        return;
    const VrStatus &st = m_vrManager.status();
    const VrSettings vr = m_settings.vr;
    bool available = true;
    if (vr.mirror.kind == CaptureKind::VrMirror) {
        VrWindowInfo w;
        if (!vr.windowId.isEmpty()) {
            bool remapped = false;
            available = findMirrorWindow(st, vr, &w, &remapped);
            if (available && remapped) {
                AppSettings s = m_settings;
                adoptMirrorWindow(s, w);
                applySettings(s);
            }
        } else {
            available = !vr.mirror.restoreToken.isEmpty() || st.active
                        || !m_vrManager.primaryMirrorWindow().id.isEmpty();
        }
    } else if (vr.mirror.kind == CaptureKind::Window) {
        VrWindowInfo w;
        available = !vr.windowId.isEmpty() && findWindowById(st, vr.windowId, &w) && !w.minimized;
    }
    if (!available)
        return;
    m_vrMirrorMissing = false;
    m_vrCaptureLost = false;
    showMessage(QStringLiteral("VR capture source is back. Reopening capture..."),
                QStringLiteral("info"));
    if (!ensureCapture()) {
        m_vrCaptureLost = true;
        QTimer::singleShot(2000, this, [this]() { triggerVrRecovery(); });
    }
    emit captureChanged();
}

} // namespace nb
