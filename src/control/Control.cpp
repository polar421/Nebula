// SPDX-License-Identifier: GPL-3.0-or-later
#include "control/Control.h"

#include "app/AppController.h"
#include "app/Models.h"
#include "core/Core.h"
#include "output/MediaSession.h"
#include "output/RecordingIdentity.h"
#include "output/Remux.h"
#include "overlay/OverlayIpc.h"
#include "config/SecretStore.h"
#include "core/TestAuthorization.h"
#include "stream/StreamSupport.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QGuiApplication>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStorageInfo>
#include <QUrl>

#include <algorithm>

namespace nb {
namespace {

QString serverOrigin(const QString &url);

QJsonObject redactSettings(QJsonObject o)
{
    if (o.contains(QStringLiteral("stream"))) {
        QJsonObject st = o.value(QStringLiteral("stream")).toObject();
        const QString key = st.value(QStringLiteral("stream_key")).toString();
        const bool configured = !key.isEmpty();
        st.remove(QStringLiteral("stream_key"));
        const QString configuredUrl = st.value(QStringLiteral("server_url")).toString();
        if (!configuredUrl.isEmpty()) {
            st.insert(QStringLiteral("server_url"), serverOrigin(configuredUrl));
            st.insert(QStringLiteral("server_url_configured"), true);
        }
        st.insert(QStringLiteral("key_configured"), configured);
        QJsonArray dests = st.value(QStringLiteral("destinations")).toArray();
        for (int i = 0; i < dests.size(); ++i) {
            QJsonObject d = dests.at(i).toObject();
            const bool hasKey = !d.value(QStringLiteral("stream_key")).toString().isEmpty();
            d.remove(QStringLiteral("stream_key"));
            d.insert(QStringLiteral("key_configured"), hasKey);
            const QString dUrl = d.value(QStringLiteral("server_url")).toString();
            if (!dUrl.isEmpty()) {
                d.insert(QStringLiteral("server_url"), serverOrigin(dUrl));
                d.insert(QStringLiteral("server_url_configured"), true);
            }
            dests.replace(i, d);
        }
        st.insert(QStringLiteral("destinations"), dests);
        o.insert(QStringLiteral("stream"), st);
    }
    for (const char *key : {"recording_source", "vr"}) {
        if (!o.contains(QLatin1String(key)))
            continue;
        QJsonObject block = o.value(QLatin1String(key)).toObject();
        if (key == QLatin1String("vr") && block.contains(QStringLiteral("mirror"))) {
            QJsonObject mirror = block.value(QStringLiteral("mirror")).toObject();
            mirror.remove(QStringLiteral("token"));
            block.insert(QStringLiteral("mirror"), mirror);
        } else {
            block.remove(QStringLiteral("token"));
        }
        o.insert(QLatin1String(key), block);
    }
    return o;
}

QString permissionName(Control::Permission p)
{
    switch (p) {
    case Control::Permission::ReadOnly: return QStringLiteral("read-only");
    case Control::Permission::Controlled: return QStringLiteral("controlled");
    case Control::Permission::Full: return QStringLiteral("full");
    }
    return QStringLiteral("controlled");
}

QString serverOrigin(const QString &url)
{
    if (url.isEmpty())
        return {};
    const QUrl parsed(url);
    if (!parsed.isValid() || parsed.host().isEmpty())
        return {};
    QString origin = parsed.scheme() + QStringLiteral("://") + parsed.host();
    if (parsed.port() > 0)
        origin += QLatin1Char(':') + QString::number(parsed.port());
    return origin;
}

QString codecKey(Codec c) { return c == Codec::HEVC ? QStringLiteral("hevc") : QStringLiteral("h264"); }
QString modeKey(BitrateMode m)
{
    switch (m) {
    case BitrateMode::Quality: return QStringLiteral("quality");
    case BitrateMode::Auto: return QStringLiteral("auto");
    case BitrateMode::Manual: return QStringLiteral("manual");
    case BitrateMode::Cbr: return QStringLiteral("cbr");
    case BitrateMode::Vbr: return QStringLiteral("vbr");
    }
    return QStringLiteral("quality");
}
QString qualityKey(QualityPreset q)
{
    switch (q) {
    case QualityPreset::SmallFiles: return QStringLiteral("small");
    case QualityPreset::Balanced: return QStringLiteral("balanced");
    case QualityPreset::HighQuality: return QStringLiteral("high");
    case QualityPreset::Maximum: return QStringLiteral("maximum");
    }
    return QStringLiteral("balanced");
}
QString encoderKey(EncoderPreference e)
{
    switch (e) {
    case EncoderPreference::Auto: return QStringLiteral("auto");
    case EncoderPreference::Hardware: return QStringLiteral("hardware");
    case EncoderPreference::Software: return QStringLiteral("software");
    }
    return QStringLiteral("auto");
}

QJsonObject appRecordingStats(const MediaSession::Stats &s, bool active, bool paused)
{
    QJsonObject o;
    o.insert(QStringLiteral("active"), active);
    o.insert(QStringLiteral("paused"), paused);
    o.insert(QStringLiteral("duration_seconds"), double(s.durationMs) / 1000.0);
    o.insert(QStringLiteral("duration"), humanDuration(s.durationMs / 1000));
    o.insert(QStringLiteral("bytes"), double(s.bytes));
    o.insert(QStringLiteral("size"), humanBytes(s.bytes));
    o.insert(QStringLiteral("kbps"), s.videoKbps);
    o.insert(QStringLiteral("bitrate"), s.videoKbps > 0 ? humanBitrate(s.videoKbps) : QStringLiteral("--"));
    o.insert(QStringLiteral("fps"), s.fps);
    o.insert(QStringLiteral("dropped_frames"), s.droppedFrames);
    o.insert(QStringLiteral("encoded_frames"), s.encodedFrames);
    o.insert(QStringLiteral("encode_ms"), s.encodeMs);
    o.insert(QStringLiteral("encoder"), s.encoder);
    o.insert(QStringLiteral("pixel_format"), s.pixelFormat);
    o.insert(QStringLiteral("path"), s.path);
    o.insert(QStringLiteral("state"), s.state);
    o.insert(QStringLiteral("error"), s.error);
    o.insert(QStringLiteral("width"), s.size.isValid() ? s.size.width() : 0);
    o.insert(QStringLiteral("height"), s.size.isValid() ? s.size.height() : 0);
    return o;
}

} // namespace

static bool schemaTypeMatches(const QString &type, const QJsonValue &value)
{
    if (type == QLatin1String("object"))
        return value.isObject();
    if (type == QLatin1String("array"))
        return value.isArray();
    if (type == QLatin1String("string"))
        return value.isString();
    if (type == QLatin1String("boolean"))
        return value.isBool();
    if (type == QLatin1String("null"))
        return value.isNull();
    if (type == QLatin1String("number") || type == QLatin1String("integer")) {
        if (!value.isDouble())
            return false;
        const double d = value.toDouble();
        if (!std::isfinite(d))
            return false;
        return type == QLatin1String("number") || d == std::floor(d);
    }
    return false;
}

bool Control::validateSchema(const QJsonObject &schema, const QJsonValue &value,
                             QString *error, const QString &path)
{
    auto fail = [error, &path](const QString &message) {
        if (error) {
            *error = path.isEmpty() ? message
                                    : QStringLiteral("Invalid value for '%1': %2").arg(path, message);
        }
        return false;
    };
    if (schema.isEmpty())
        return true;
    if (value.isNull()) {
        if (schema.value(QStringLiteral("nullable")).toBool()
            || schema.value(QStringLiteral("type")).toString() == QLatin1String("null"))
            return true;
        return fail(QStringLiteral("null is not allowed."));
    }
    const QJsonValue typeValue = schema.value(QStringLiteral("type"));
    if (!typeValue.isUndefined()) {
        bool ok = false;
        if (typeValue.isArray()) {
            for (const QJsonValue &t : typeValue.toArray()) {
                if (schemaTypeMatches(t.toString(), value)) {
                    ok = true;
                    break;
                }
            }
        } else {
            ok = schemaTypeMatches(typeValue.toString(), value);
        }
        if (!ok)
            return fail(QStringLiteral("expected %1.")
                            .arg(typeValue.isArray() ? QStringLiteral("a supported type")
                                                     : typeValue.toString()));
    }
    if (schema.contains(QStringLiteral("enum"))) {
        bool found = false;
        for (const QJsonValue &v : schema.value(QStringLiteral("enum")).toArray()) {
            if (v == value) {
                found = true;
                break;
            }
        }
        if (!found)
            return fail(QStringLiteral("value is not in the allowed enum list."));
    }
    if (value.isDouble()) {
        const double d = value.toDouble();
        if (schema.contains(QStringLiteral("minimum"))
            && d < schema.value(QStringLiteral("minimum")).toDouble())
            return fail(QStringLiteral("must be at least %1.")
                            .arg(schema.value(QStringLiteral("minimum")).toDouble()));
        if (schema.contains(QStringLiteral("maximum"))
            && d > schema.value(QStringLiteral("maximum")).toDouble())
            return fail(QStringLiteral("must be at most %1.")
                            .arg(schema.value(QStringLiteral("maximum")).toDouble()));
    }
    if (value.isString()) {
        const QString s = value.toString();
        if (schema.contains(QStringLiteral("minLength"))
            && s.size() < schema.value(QStringLiteral("minLength")).toInt())
            return fail(QStringLiteral("must contain at least %1 characters.")
                            .arg(schema.value(QStringLiteral("minLength")).toInt()));
        if (schema.contains(QStringLiteral("maxLength"))
            && s.size() > schema.value(QStringLiteral("maxLength")).toInt())
            return fail(QStringLiteral("must contain at most %1 characters.")
                            .arg(schema.value(QStringLiteral("maxLength")).toInt()));
    }
    if (value.isArray()) {
        const QJsonArray a = value.toArray();
        if (schema.contains(QStringLiteral("minItems"))
            && a.size() < schema.value(QStringLiteral("minItems")).toInt())
            return fail(QStringLiteral("must contain at least %1 items.")
                            .arg(schema.value(QStringLiteral("minItems")).toInt()));
        if (schema.contains(QStringLiteral("maxItems"))
            && a.size() > schema.value(QStringLiteral("maxItems")).toInt())
            return fail(QStringLiteral("must contain at most %1 items.")
                            .arg(schema.value(QStringLiteral("maxItems")).toInt()));
        if (schema.value(QStringLiteral("items")).isObject()) {
            const QJsonObject itemSchema = schema.value(QStringLiteral("items")).toObject();
            for (int i = 0; i < a.size(); ++i) {
                const QString p = path.isEmpty() ? QStringLiteral("[%1]").arg(i)
                                                 : QStringLiteral("%1[%2]").arg(path).arg(i);
                if (!validateSchema(itemSchema, a.at(i), error, p))
                    return false;
            }
        }
    }
    if (value.isObject()) {
        const QJsonObject obj = value.toObject();
        const QJsonObject props = schema.value(QStringLiteral("properties")).toObject();
        for (const QJsonValue &req : schema.value(QStringLiteral("required")).toArray()) {
            const QString key = req.toString();
            if (!obj.contains(key))
                return fail(path.isEmpty() ? QStringLiteral("Missing required property '%1'.").arg(key)
                                           : QStringLiteral("missing required property '%1'.").arg(key));
        }
        for (auto it = obj.begin(); it != obj.end(); ++it) {
            const QString key = it.key();
            const QString p = path.isEmpty() ? key : path + QLatin1Char('.') + key;
            if (props.contains(key)) {
                if (!validateSchema(props.value(key).toObject(), it.value(), error, p))
                    return false;
                continue;
            }
            const QJsonValue extra = schema.value(QStringLiteral("additionalProperties"));
            if (extra.isBool() && !extra.toBool())
                return fail(path.isEmpty() ? QStringLiteral("Unknown property '%1'.").arg(key)
                                           : QStringLiteral("unknown property '%1'.").arg(key));
            if (extra.isObject()
                && !validateSchema(extra.toObject(), it.value(), error, p))
                return false;
        }
    }
    return true;
}

QString Control::resourceTopic(const QString &uri)
{
    if (uri == QLatin1String("recorder://status"))
        return QStringLiteral("recorder");
    if (uri == QLatin1String("recorder://settings"))
        return QStringLiteral("settings");
    if (uri == QLatin1String("recorder://capabilities"))
        return QStringLiteral("capabilities");
    if (uri == QLatin1String("recording://status"))
        return QStringLiteral("recording");
    if (uri.startsWith(QLatin1String("recording://")))
        return QStringLiteral("recording-library");
    if (uri == QLatin1String("output://recording"))
        return QStringLiteral("recording");
    if (uri == QLatin1String("output://streaming"))
        return QStringLiteral("streaming");
    if (uri.startsWith(QLatin1String("output://")))
        return QStringLiteral("output");
    if (uri == QLatin1String("streaming://destinations"))
        return QStringLiteral("streaming-destinations");
    if (uri == QLatin1String("streaming://audio"))
        return QStringLiteral("streaming-audio");
    if (uri.startsWith(QLatin1String("streaming://")))
        return QStringLiteral("streaming");
    if (uri == QLatin1String("audio://streaming-mix"))
        return QStringLiteral("streaming-audio");
    if (uri == QLatin1String("audio://recording-mix") || uri == QLatin1String("audio://tracks"))
        return QStringLiteral("recording-audio");
    if (uri.startsWith(QLatin1String("audio://")))
        return QStringLiteral("audio");
    if (uri == QLatin1String("video://capabilities"))
        return QStringLiteral("capabilities");
    if (uri.startsWith(QLatin1String("video://")))
        return QStringLiteral("video");
    if (uri.startsWith(QLatin1String("vr://")) || uri.startsWith(QLatin1String("wivrn://")))
        return QStringLiteral("vr");
    if (uri.startsWith(QLatin1String("profiles://")))
        return QStringLiteral("profiles");
    if (uri.startsWith(QLatin1String("performance://")) || uri.startsWith(QLatin1String("system://")))
        return QStringLiteral("performance");
    if (uri.startsWith(QLatin1String("diagnostics://")))
        return QStringLiteral("diagnostics");
    if (uri.startsWith(QLatin1String("overlay://")))
        return QStringLiteral("overlay");
    if (uri.startsWith(QLatin1String("mcp://")))
        return QStringLiteral("mcp");
    return uri.section(QStringLiteral("://"), 0, 0);
}

QStringList Control::topicsForTool(const QString &name, const QJsonObject &args) const
{
    auto list = [](std::initializer_list<const char *> values) {
        QStringList out;
        for (const char *v : values)
            out << QString::fromLatin1(v);
        return out;
    };
    if (name == QLatin1String("set_recording_directory") || name == QLatin1String("set_recording_settings"))
        return args.contains(QStringLiteral("destination")) || name == QLatin1String("set_recording_directory")
                   ? list({"recording", "recording-library", "recording-storage", "settings", "output"})
                   : list({"recording", "video", "settings"});
    if (name.startsWith(QLatin1String("set_recording")))
        return list({"recording", "video", "settings", "output"});
    if (name == QLatin1String("set_video_settings") || name == QLatin1String("set_video_preset")) {
        const QString profile = args.value(QStringLiteral("profile")).toString(
            args.value(QStringLiteral("id")).toString());
        if (profile.contains(QStringLiteral("streaming"), Qt::CaseInsensitive))
            return list({"video", "streaming", "settings"});
        if (profile.contains(QStringLiteral("vr"), Qt::CaseInsensitive))
            return list({"video", "vr", "settings"});
        return list({"video", "recording", "settings"});
    }
    if (name == QLatin1String("delete_recording") || name == QLatin1String("rename_recording"))
        return list({"recording", "recording-library"});
    if (name.contains(QStringLiteral("stream_destination")) || name == QLatin1String("set_active_stream_destination"))
        return list({"streaming", "streaming-destinations", "settings"});
    if (name.contains(QStringLiteral("stream_audio")) || name.contains(QStringLiteral("streaming_audio")))
        return list({"streaming", "streaming-audio", "audio", "settings"});
    if (name.contains(QStringLiteral("stream")) || name == QLatin1String("set_stream_settings"))
        return list({"streaming", "recorder", "output", "settings"});
    if (name.contains(QStringLiteral("audio")))
        return list({"audio", "recording-audio", "streaming-audio", "recording", "streaming", "settings"});
    if (name.contains(QStringLiteral("vr")) || name.contains(QStringLiteral("wivrn")))
        return list({"vr", "video", "recording"});
    if (name.contains(QStringLiteral("overlay")) || name.contains(QStringLiteral("display"))
        || name.contains(QStringLiteral("shortcut")))
        return list({"overlay"});
    if (name.contains(QStringLiteral("profile")) || name.contains(QStringLiteral("scene")))
        return list({"profiles", "recorder", "settings", "video"});
    if (name.contains(QStringLiteral("performance")) || name.contains(QStringLiteral("benchmark"))
        || name.contains(QStringLiteral("system")))
        return list({"performance", "diagnostics"});
    if (name.startsWith(QLatin1String("start_")) || name.startsWith(QLatin1String("stop_"))
        || name.startsWith(QLatin1String("pause_")) || name.startsWith(QLatin1String("resume_")))
        return list({"recorder", "recording", "streaming", "output"});
    return list({"recorder", "settings"});
}

Control::Control(AppController *app, QObject *parent)
    : QObject(parent)
    , m_app(app)
{
    m_storePath = QDir(configDir()).filePath(QStringLiteral("profiles.json"));
    loadStore();
    ensureStoreShape();
    if (m_app) {
        auto notify = [this](std::initializer_list<const char *> topics) {
            // During a tool invocation the exact changed topics are emitted
            // from invoke(); app-wide state signals would otherwise mark every
            // subscribed status resource as changed for a single setting edit.
            if (m_inToolInvoke)
                return;
            emit changed();
            QStringList list;
            for (const char *t : topics)
                list << QString::fromLatin1(t);
            emit resourcesChanged(list);
        };
        connect(m_app, &AppController::stateChanged, this, [notify]() {
            notify({"recorder", "recording", "output", "settings", "profiles", "streaming"});
        });
        connect(m_app, &AppController::statsChanged, this, [notify]() {
            notify({"recorder", "recording", "output", "streaming", "performance"});
        });
        connect(m_app, &AppController::captureChanged, this, [notify]() {
            notify({"recorder", "recording", "streaming", "output"});
        });
        connect(m_app, &AppController::devicesChanged, this, [notify]() {
            notify({"audio", "settings"});
        });
        connect(m_app, &AppController::vrStatusChanged, this, [notify]() {
            notify({"vr"});
        });
        connect(m_app, &AppController::capsChanged, this, [notify]() {
            notify({"capabilities", "performance", "video"});
        });
        connect(m_app, &AppController::destinationsChanged, this, [notify]() {
            notify({"streaming", "streaming-destinations", "settings"});
        });
        connect(m_app, &AppController::presetsChanged, this, [notify]() {
            notify({"video", "recording", "streaming", "vr", "profiles"});
        });
        connect(m_app, &AppController::overlayChanged, this, [notify]() {
            notify({"overlay"});
        });
    }
}

void Control::setClientInfo(const QString &name, const QString &version)
{
    m_clientName = name;
    m_clientVersion = version;
}

Control::Result Control::ok(const QJsonObject &data) const
{
    Result r;
    r.ok = true;
    r.data = data;
    return r;
}

Control::Result Control::fail(const QString &code, const QString &message) const
{
    Result r;
    r.ok = false;
    r.code = code;
    r.message = message;
    return r;
}

Control::ApprovalResult Control::requireSensitiveApproval(const QString &action,
                                                         const QJsonObject &details) const
{
    const QString target = details.value(QStringLiteral("path")).toString(
        details.value(QStringLiteral("directory")).toString());
    const bool localTest = details.value(QStringLiteral("local_test")).toBool();
    const TestAuthorization auth = TestAuthorization::fromEnvironment();
    const bool isRecordingMutation = action == QLatin1String("delete_recording")
                                     || action == QLatin1String("change_recording_directory");
    const bool isCredentialAction = action == QLatin1String("change_stream_credentials")
                                    || action == QLatin1String("delete_stream_credentials");
    const bool isPublicStream = action == QLatin1String("start_public_stream");

    if (auth.active()) {
        if (isRecordingMutation && auth.allowsOperation(QStringLiteral("recording"))
            && auth.allowsPath(target))
            return {true, {}, {}};
        if (isCredentialAction && auth.allowsOperation(QStringLiteral("credentials")))
            return {true, {}, {}};
        if (action == QLatin1String("start_streaming") && localTest
            && auth.allowsOperation(QStringLiteral("streaming")))
            return {true, {}, {}};
    }
    // --trusted supports deliberate local automation for disposable local
    // resources. It is not consent for public broadcasts, public credentials
    // or recordings outside the temporary test area.
    if (m_trusted && !isPublicStream) {
        if (isRecordingMutation && isInsideTempPath(target))
            return {true, {}, {}};
        if (isCredentialAction && localTest)
            return {true, {}, {}};
        if (action == QLatin1String("start_streaming") && localTest)
            return {true, {}, {}};
    }
    if (action == QLatin1String("start_public_stream")) {
        // Public broadcasts need an explicit interactive approval. Automated
        // Testing Mode only authorizes localhost test streams.
        const QString host = details.value(QStringLiteral("host")).toString();
        if (host.isEmpty())
            return {false, QStringLiteral("approval_required"),
                    QStringLiteral("Starting a public livestream requires explicit user approval. Use a localhost RTMP destination for tests.")};
    }

    QString detail = details.value(QStringLiteral("detail")).toString();
    if (detail.isEmpty()) {
        if (action == QLatin1String("delete_recording"))
            detail = QStringLiteral("Permanently delete the Nebula recording \"%1\"? This cannot be undone.")
                         .arg(QFileInfo(target).fileName());
        else if (action == QLatin1String("change_recording_directory"))
            detail = QStringLiteral("Change the recordings folder to \"%1\"?").arg(target);
        else if (action == QLatin1String("start_public_stream"))
            detail = QStringLiteral("Start a PUBLIC livestream to %1?").arg(target);
        else if (action == QLatin1String("change_stream_credentials"))
            detail = QStringLiteral("Change streaming credentials or destination \"%1\"?").arg(target);
        else
            detail = QStringLiteral("Allow this sensitive operation?");
    }
    // When MCP runs inside the GUI engine, ask the local approval dialog
    // directly. A nested event loop keeps QML responsive while the MCP call
    // waits. Headless engines refuse unless a separate desktop bridge is
    // available (tests use a small approval bridge).
    if (m_app->hasOverlayWindow()) {
        const bool approved = m_app->requestUserApprovalBlocking(action, detail, 115000);
        if (!approved)
            return {false, QStringLiteral("confirmation_required"),
                    QStringLiteral("The user did not approve this sensitive operation. The request was denied and nothing changed.")};
        return {true, {}, {}};
    }
    QJsonObject params;
    params.insert(QStringLiteral("action"), action);
    params.insert(QStringLiteral("target"), target);
    params.insert(QStringLiteral("detail"), detail);
    params.insert(QStringLiteral("detail_name"), QFileInfo(target).fileName());
    QString error;
    const QJsonObject result = overlayCall(QStringLiteral("approve_recording_action"), params,
                                           &error, 115000);
    if (!error.isEmpty())
        return {false, QStringLiteral("approval_unavailable"),
                QStringLiteral("User approval is unavailable. Start the Nebula desktop app to approve this sensitive operation, "
                               "or use an explicitly authorized Automated Testing Mode session.")};
    if (!result.value(QStringLiteral("approved")).toBool())
        return {false, QStringLiteral("confirmation_required"),
                QStringLiteral("The user did not approve this sensitive operation. The request was denied and nothing changed.")};
    return {true, {}, {}};
}

bool Control::allows(const Tool &tool) const
{
    return int(m_permission) >= int(tool.minimum);
}

bool Control::needsConfirmation(const Tool &tool, const QJsonObject &args) const
{
    if (!tool.destructive || m_trusted)
        return false;
    return !args.value(QStringLiteral("confirm")).toBool();
}

QJsonObject Control::videoJson(const VideoSettings &v) const
{
    QJsonObject o;
    o.insert(QStringLiteral("width"), v.width);
    o.insert(QStringLiteral("height"), v.height);
    o.insert(QStringLiteral("fps"), v.fps);
    o.insert(QStringLiteral("codec"), codecKey(v.codec));
    o.insert(QStringLiteral("codec_label"), codecName(v.codec));
    o.insert(QStringLiteral("ten_bit"), v.tenBit);
    o.insert(QStringLiteral("color_format"),
             v.colorFormat.isEmpty() ? (v.tenBit ? QStringLiteral("p010le")
                                                 : QStringLiteral("yuv420p"))
                                     : v.colorFormat);
    o.insert(QStringLiteral("color_format_auto"), v.colorFormat.isEmpty());
    o.insert(QStringLiteral("range"), v.range == ColorRange::Full ? QStringLiteral("full")
                                                                  : QStringLiteral("limited"));
    o.insert(QStringLiteral("scaling"), v.scaling);
    o.insert(QStringLiteral("encoder_preset"), v.encoderPreset.isEmpty()
                                                        ? QStringLiteral("auto")
                                                        : v.encoderPreset);
    o.insert(QStringLiteral("custom_options"), v.customOptions);
    o.insert(QStringLiteral("cursor"), v.recordCursor);
    o.insert(QStringLiteral("crop_left"), v.cropLeft);
    o.insert(QStringLiteral("crop_top"), v.cropTop);
    o.insert(QStringLiteral("crop_right"), v.cropRight);
    o.insert(QStringLiteral("crop_bottom"), v.cropBottom);
    o.insert(QStringLiteral("aspect_ratio"), v.aspectRatio);
    QJsonObject crop;
    crop.insert(QStringLiteral("left"), v.cropLeft);
    crop.insert(QStringLiteral("top"), v.cropTop);
    crop.insert(QStringLiteral("right"), v.cropRight);
    crop.insert(QStringLiteral("bottom"), v.cropBottom);
    crop.insert(QStringLiteral("aspect_ratio"), v.aspectRatio);
    o.insert(QStringLiteral("crop"), crop);
    o.insert(QStringLiteral("bitrate_mode"), modeKey(v.mode));
    o.insert(QStringLiteral("quality"), qualityKey(v.quality));
    o.insert(QStringLiteral("bitrate_kbps"), v.bitrateKbps);
    o.insert(QStringLiteral("min_bitrate_kbps"), v.minBitrateKbps);
    o.insert(QStringLiteral("max_bitrate_kbps"), v.maxBitrateKbps);
    o.insert(QStringLiteral("encoder"), encoderKey(v.encoder));
    o.insert(QStringLiteral("keyframe_seconds"), v.keyframeSeconds);
    o.insert(QStringLiteral("max_file_size_mb"), v.maxFileSizeMb);
    o.insert(QStringLiteral("ten_bit_available"), m_app->caps().value(QStringLiteral("tenbit")).toBool());
    o.insert(QStringLiteral("quality_driven"), BitratePlanner::isQualityDriven(v.mode));
    o.insert(QStringLiteral("applies_to"),
             m_app->isRecording() ? QStringLiteral("next recording")
                                  : QStringLiteral("next start"));
    return o;
}

QJsonObject Control::audioJson(const AudioProfile &a, bool recording) const
{
    QJsonObject o;
    o.insert(QStringLiteral("profile"), recording ? QStringLiteral("recording")
                                                    : QStringLiteral("streaming"));
    o.insert(QStringLiteral("mic_enabled"), a.micEnabled);
    o.insert(QStringLiteral("mic_node"), a.micNode);
    o.insert(QStringLiteral("mic_label"), a.micLabel);
    o.insert(QStringLiteral("mic_volume"), a.micVolume);
    o.insert(QStringLiteral("mic_muted"), a.micMuted);
    o.insert(QStringLiteral("mic_monitor"), a.micMonitor);
    o.insert(QStringLiteral("mic_monitor_volume"), a.micMonitorVolume);
    o.insert(QStringLiteral("mic_gain_db"), a.micGainDb);
    o.insert(QStringLiteral("mic_noise_suppression"), a.micNoiseSuppression);
    o.insert(QStringLiteral("mic_noise_gate_enabled"), a.micNoiseGateEnabled);
    o.insert(QStringLiteral("mic_noise_gate_threshold_db"), a.micNoiseGateThresholdDb);
    o.insert(QStringLiteral("mic_compressor_enabled"), a.micCompressorEnabled);
    o.insert(QStringLiteral("mic_compressor_threshold_db"), a.micCompressorThresholdDb);
    o.insert(QStringLiteral("mic_compressor_ratio"), a.micCompressorRatio);
    o.insert(QStringLiteral("mic_channel"), a.micChannel);
    o.insert(QStringLiteral("desktop_enabled"), a.desktopEnabled);
    o.insert(QStringLiteral("desktop_sink"), a.desktopSink);
    o.insert(QStringLiteral("desktop_volume"), a.desktopVolume);
    o.insert(QStringLiteral("desktop_muted"), a.desktopMuted);
    o.insert(QStringLiteral("apps_enabled"), a.appsEnabled);
    o.insert(QStringLiteral("apps_follow_default"), a.appsFollowDefault);
    o.insert(QStringLiteral("apps_volume"), a.appsVolume);
    o.insert(QStringLiteral("apps_muted"), a.appsMuted);
    o.insert(QStringLiteral("apps_mode"), appRoutingModeName(a.appMode));
    o.insert(QStringLiteral("app_mode"), appRoutingModeName(a.appMode));
    o.insert(QStringLiteral("audio_codec"), a.audioCodec);
    o.insert(QStringLiteral("audio_sample_rate"), a.audioSampleRate);
    o.insert(QStringLiteral("audio_channels"), a.audioChannels);
    o.insert(QStringLiteral("audio_bitrate_kbps"), a.audioBitrateKbps);
    o.insert(QStringLiteral("track_count"), a.trackCount);
    QJsonArray tracks;
    for (int i = 0; i < a.trackCount && i < a.tracks.size(); ++i) {
        const TrackSelection &tr = a.tracks[i];
        QJsonObject t;
        t.insert(QStringLiteral("index"), i);
        t.insert(QStringLiteral("name"), tr.name.isEmpty()
                                               ? QStringLiteral("Track %1").arg(i + 1)
                                               : tr.name);
        t.insert(QStringLiteral("enabled"), tr.enabled);
        t.insert(QStringLiteral("volume"), tr.volume);
        t.insert(QStringLiteral("muted"), tr.muted);
        t.insert(QStringLiteral("desktop"), tr.desktop);
        t.insert(QStringLiteral("mic"), tr.mic);
        t.insert(QStringLiteral("apps"), tr.apps);
        t.insert(QStringLiteral("app_names"), QJsonArray::fromStringList(tr.appNames));
        tracks.append(t);
    }
    o.insert(QStringLiteral("tracks"), tracks);
    QJsonArray apps;
    for (const AppSelection &s : a.apps) {
        QJsonObject e;
        e.insert(QStringLiteral("app"), s.appName);
        e.insert(QStringLiteral("node"), s.nodeName);
        e.insert(QStringLiteral("display"), s.display);
        e.insert(QStringLiteral("enabled"), s.enabled);
        e.insert(QStringLiteral("volume"), s.volume);
        e.insert(QStringLiteral("muted"), s.muted);
        e.insert(QStringLiteral("app_id"), s.appId);
        e.insert(QStringLiteral("icon"), s.icon);
        e.insert(QStringLiteral("process_id"), s.processId);
        apps.append(e);
    }
    o.insert(QStringLiteral("applications"), apps);
    return o;
}

QJsonObject Control::sourceJson(const SourceSettings &s) const
{
    QJsonObject o;
    o.insert(QStringLiteral("kind"), kindName(s.kind));
    o.insert(QStringLiteral("kind_index"), int(s.kind));
    o.insert(QStringLiteral("label"), s.label);
    o.insert(QStringLiteral("node"), s.pipewireNode);
    o.insert(QStringLiteral("has_token"), !s.restoreToken.isEmpty());
    return o;
}

QJsonObject Control::streamDestinationsJson() const
{
    const StreamSettings &s = m_app->appSettings().stream;
    QJsonArray dests;
    for (const QVariant &v : m_app->streamDestinations()) {
        const QVariantMap m = v.toMap();
        QJsonObject d;
        d.insert(QStringLiteral("id"), m.value(QStringLiteral("id")).toString());
        d.insert(QStringLiteral("name"), m.value(QStringLiteral("name")).toString());
        d.insert(QStringLiteral("provider"), m.value(QStringLiteral("provider")).toString());
        d.insert(QStringLiteral("provider_index"), m.value(QStringLiteral("provider_index")).toInt());
        d.insert(QStringLiteral("server_url"), m.value(QStringLiteral("server_url_origin")).toString());
        d.insert(QStringLiteral("rtmps"), m.value(QStringLiteral("rtmps")).toBool());
        d.insert(QStringLiteral("key_configured"), m.value(QStringLiteral("key_configured")).toBool());
        d.insert(QStringLiteral("supports_hevc"), m.value(QStringLiteral("supports_hevc")).toBool());
        d.insert(QStringLiteral("active"), m.value(QStringLiteral("active")).toBool());
        d.insert(QStringLiteral("server_preset"), m.value(QStringLiteral("server_preset")).toString());
        d.insert(QStringLiteral("max_kbps"), m.value(QStringLiteral("max_kbps")).toInt());
        dests.append(d);
    }
    QJsonObject o;
    o.insert(QStringLiteral("active_destination_id"), s.activeDestinationId);
    o.insert(QStringLiteral("active_destination_name"), m_app->streamDestinationName());
    o.insert(QStringLiteral("count"), dests.size());
    o.insert(QStringLiteral("destinations"), dests);
    return o;
}

QJsonObject Control::streamJson() const
{
    const AppSettings settings = m_app->appSettings();
    const StreamSettings &s = settings.stream;
    QJsonObject o;
    o.insert(QStringLiteral("provider"), streamProviderName(s.provider));
    o.insert(QStringLiteral("provider_index"), int(s.provider));
    o.insert(QStringLiteral("server_url"), serverOrigin(StreamSupport::serverUrlFor(s)));
    o.insert(QStringLiteral("server_url_configured"), !s.serverUrl.isEmpty());
    o.insert(QStringLiteral("default_url"), streamProviderUrl(s.provider));
    o.insert(QStringLiteral("key_configured"), !s.streamKey.isEmpty());
    o.insert(QStringLiteral("preview"), s.previewEnabled);
    o.insert(QStringLiteral("auto_reconnect"), s.autoReconnect);
    o.insert(QStringLiteral("reconnect_max_attempts"), s.reconnectMaxAttempts);
    o.insert(QStringLiteral("reconnect_initial_delay_ms"), s.reconnectInitialDelayMs);
    o.insert(QStringLiteral("reconnect_max_delay_ms"), s.reconnectMaxDelayMs);
    o.insert(QStringLiteral("auto_bitrate_min_kbps"), s.autoBitrateMinKbps);
    o.insert(QStringLiteral("auto_bitrate_max_kbps"), s.autoBitrateMaxKbps);
    o.insert(QStringLiteral("active_destination_id"), s.activeDestinationId);
    o.insert(QStringLiteral("destination_name"), m_app->streamDestinationName());
    o.insert(QStringLiteral("destination_count"), s.destinations.size());
    o.insert(QStringLiteral("destinations"), streamDestinationsJson().value(QStringLiteral("destinations")));
    const StreamDestination *dest = activeStreamDestination(s);
    o.insert(QStringLiteral("supports_hevc"), dest && dest->supportsHevc);
    o.insert(QStringLiteral("destination_max_kbps"), StreamSupport::providerMaxFor(s));
    o.insert(QStringLiteral("key_storage"), SecretStore::available()
                                                 ? QStringLiteral("system_keyring")
                                                 : QStringLiteral("protected_settings_file"));
    o.insert(QStringLiteral("video"), videoJson(settings.streamingVideo));
    o.insert(QStringLiteral("audio"), audioJson(settings.streamingAudio, false));
    QStringList warnings;
    QString error;
    if (m_app->capsReady()) {
        const bool valid = StreamSupport::validateStream(settings, HardwareCaps::cached(), false,
                                                         &error, &warnings);
        QJsonObject validation{{QStringLiteral("valid"), valid},
                               {QStringLiteral("error"), sanitizeText(error)},
                               {QStringLiteral("warnings"), QJsonArray::fromStringList(warnings)}};
        o.insert(QStringLiteral("validation"), validation);
    }
    QJsonArray presets;
    for (const QVariant &v : m_app->streamPresets())
        presets.append(QJsonObject::fromVariantMap(v.toMap()));
    o.insert(QStringLiteral("presets"), presets);
    return o;
}

QJsonObject Control::streamStatusJson() const
{
    const StreamSettings &st = m_app->appSettings().stream;
    const MediaSession::Stats s = m_app->streamStats();
    QJsonObject o = appRecordingStats(s, m_app->isStreaming(), false);
    o.remove(QStringLiteral("path"));
    o.insert(QStringLiteral("live"), m_app->isStreaming());
    o.insert(QStringLiteral("state"), m_app->streamState());
    o.insert(QStringLiteral("reconnecting"), m_app->streamReconnecting());
    o.insert(QStringLiteral("reconnect_attempt"), m_app->streamReconnectAttempt());
    o.insert(QStringLiteral("reconnect_max_attempts"), st.reconnectMaxAttempts);
    o.insert(QStringLiteral("auto_reconnect"), st.autoReconnect);
    o.insert(QStringLiteral("destination_id"), st.activeDestinationId);
    o.insert(QStringLiteral("destination_name"), m_app->streamDestinationName());
    o.insert(QStringLiteral("provider"), streamProviderName(st.provider));
    o.insert(QStringLiteral("key_configured"), !st.streamKey.isEmpty());
    o.insert(QStringLiteral("time"), m_app->streamTime());
    o.insert(QStringLiteral("bitrate"), s.totalKbps > 0 ? humanBitrate(s.totalKbps)
                                    : (s.videoKbps > 0 ? humanBitrate(s.videoKbps) : QStringLiteral("--")));
    o.insert(QStringLiteral("current_kbps"), s.totalKbps);
    o.insert(QStringLiteral("video_kbps"), s.videoKbps);
    o.insert(QStringLiteral("audio_kbps"), s.audioKbps);
    o.insert(QStringLiteral("target_kbps"), s.targetKbps > 0 ? s.targetKbps : 0);
    o.insert(QStringLiteral("upload_kbps"), s.uploadKbps);
    o.insert(QStringLiteral("network_stability"), s.networkStability);
    o.insert(QStringLiteral("write_ms"), s.writeMs);
    o.insert(QStringLiteral("bytes"), double(s.bytes));
    o.insert(QStringLiteral("size"), humanBytes(s.bytes));
    o.insert(QStringLiteral("encoded_frames"), s.encodedFrames);
    o.insert(QStringLiteral("fps"), s.fps);
    o.insert(QStringLiteral("encode_ms"), s.encodeMs);
    o.insert(QStringLiteral("audio_tracks"), s.audioTracks);
    o.insert(QStringLiteral("audio_active"), m_app->streamAudioActive());
    o.insert(QStringLiteral("dropped_frames"), s.droppedFrames);
    o.insert(QStringLiteral("network_dropped_frames"), s.networkDroppedFrames);
    o.insert(QStringLiteral("encoder_dropped_frames"), s.encoderDroppedFrames);
    o.insert(QStringLiteral("capture_dropped_frames"), s.captureDroppedFrames);
    o.insert(QStringLiteral("encoder_lag_frames"), s.encoderLagFrames);
    o.insert(QStringLiteral("width"), s.size.isValid() ? s.size.width() : 0);
    o.insert(QStringLiteral("height"), s.size.isValid() ? s.size.height() : 0);
    o.insert(QStringLiteral("encoder"), s.encoder.isEmpty() ? m_app->streamEncoder() : s.encoder);
    o.insert(QStringLiteral("pixel_format"), s.pixelFormat);
    o.insert(QStringLiteral("note"), sanitizeText(s.note));
    const QString error = m_app->streamError().isEmpty() ? s.error : m_app->streamError();
    o.insert(QStringLiteral("error"), sanitizeText(error));
    o.insert(QStringLiteral("error_kind"), m_app->streamErrorKind().isEmpty()
                                              ? s.errorKind : m_app->streamErrorKind());
    return o;
}

QJsonObject Control::streamStatisticsJson() const
{
    const MediaSession::Stats s = m_app->streamStats();
    QJsonObject o = streamStatusJson();
    const int dropped = s.droppedFrames;
    const int totalFrames = s.encodedFrames + dropped;
    o.insert(QStringLiteral("dropped_percent"), totalFrames > 0 ? double(dropped) * 100.0 / totalFrames : 0.0);
    o.insert(QStringLiteral("video_kbps"), s.videoKbps);
    o.insert(QStringLiteral("audio_kbps"), s.audioKbps);
    o.insert(QStringLiteral("total_kbps"), s.totalKbps);
    o.insert(QStringLiteral("target_kbps"), s.targetKbps);
    o.insert(QStringLiteral("upload_kbps"), s.uploadKbps);
    o.insert(QStringLiteral("network_stability"), s.networkStability);
    o.insert(QStringLiteral("write_ms"), s.writeMs);
    o.insert(QStringLiteral("parts"), s.parts);
    o.insert(QStringLiteral("auto_bitrate_mode"), m_app->appSettings().streamingVideo.mode == BitrateMode::Auto);
    return o;
}

QJsonObject Control::streamNetworkJson() const
{
    const MediaSession::Stats s = m_app->streamStats();
    const StreamSettings &st = m_app->appSettings().stream;
    const QString url = StreamSupport::serverUrlFor(st);
    const QUrl parsed(url);
    const bool tls = url.startsWith(QStringLiteral("rtmps://"), Qt::CaseInsensitive);
    QJsonObject o;
    o.insert(QStringLiteral("live"), m_app->isStreaming());
    o.insert(QStringLiteral("state"), m_app->streamState());
    o.insert(QStringLiteral("server_host"), parsed.host());
    o.insert(QStringLiteral("server_port"), parsed.port(tls ? 443 : 1935));
    o.insert(QStringLiteral("tls"), tls);
    o.insert(QStringLiteral("upload_kbps"), s.uploadKbps);
    o.insert(QStringLiteral("total_kbps"), s.totalKbps);
    o.insert(QStringLiteral("target_kbps"), s.targetKbps);
    o.insert(QStringLiteral("network_stability"), s.networkStability);
    o.insert(QStringLiteral("write_ms"), s.writeMs);
    o.insert(QStringLiteral("network_dropped_frames"), s.networkDroppedFrames);
    o.insert(QStringLiteral("reconnecting"), m_app->streamReconnecting());
    o.insert(QStringLiteral("reconnect_attempt"), m_app->streamReconnectAttempt());
    o.insert(QStringLiteral("reconnect_max_attempts"), st.reconnectMaxAttempts);
    o.insert(QStringLiteral("auto_reconnect"), st.autoReconnect);
    o.insert(QStringLiteral("bitrate_mode"), modeKey(m_app->appSettings().streamingVideo.mode));
    o.insert(QStringLiteral("auto_bitrate_min_kbps"), st.autoBitrateMinKbps);
    o.insert(QStringLiteral("auto_bitrate_max_kbps"), st.autoBitrateMaxKbps);
    o.insert(QStringLiteral("last_error"), sanitizeText(m_app->streamError()));
    return o;
}

QJsonObject Control::streamErrorsJson() const
{
    QJsonArray entries;
    for (const QVariant &v : m_app->streamErrors()) {
        QVariantMap m = v.toMap();
        m[QStringLiteral("message")] = sanitizeText(m.value(QStringLiteral("message")).toString());
        entries.append(QJsonObject::fromVariantMap(m));
    }
    QJsonObject o;
    o.insert(QStringLiteral("last_error"), sanitizeText(m_app->streamError()));
    o.insert(QStringLiteral("last_error_kind"), m_app->streamErrorKind());
    o.insert(QStringLiteral("count"), entries.size());
    o.insert(QStringLiteral("entries"), entries);
    return o;
}

QJsonObject Control::recordingStatusJson() const
{
    const AppSettings st = m_app->appSettings();
    const MediaSession::Stats s = m_app->recordingStats();
    const bool active = m_app->isRecording();
    QJsonObject o = appRecordingStats(s, active, m_app->recordingPaused());
    const int recKbps = s.totalKbps > 0 ? s.totalKbps : s.videoKbps;
    const QString error = m_app->recordingError().isEmpty() ? s.error : m_app->recordingError();
    o.insert(QStringLiteral("recording"), active);
    o.insert(QStringLiteral("running"), active);
    o.insert(QStringLiteral("state"),
             active ? (m_app->recordingPaused() ? QStringLiteral("Paused")
                                                : (s.state.isEmpty() ? QStringLiteral("Recording") : s.state))
                    : (error.isEmpty() ? QStringLiteral("Idle") : QStringLiteral("Error")));
    o.insert(QStringLiteral("kbps"), recKbps);
    o.insert(QStringLiteral("video_kbps"), s.videoKbps);
    o.insert(QStringLiteral("audio_kbps"), s.audioKbps);
    o.insert(QStringLiteral("total_kbps"), s.totalKbps);
    o.insert(QStringLiteral("bitrate"), recKbps > 0 ? humanBitrate(recKbps) : QStringLiteral("--"));
    o.insert(QStringLiteral("fps"), s.fps);
    o.insert(QStringLiteral("configured_width"), st.recordingVideo.width);
    o.insert(QStringLiteral("configured_height"), st.recordingVideo.height);
    o.insert(QStringLiteral("configured_fps"), st.recordingVideo.fps);
    o.insert(QStringLiteral("width"), s.size.isValid() ? s.size.width() : st.recordingVideo.width);
    o.insert(QStringLiteral("height"), s.size.isValid() ? s.size.height() : st.recordingVideo.height);
    o.insert(QStringLiteral("resolution"), m_app->recordingResolution());
    o.insert(QStringLiteral("file_size_bytes"), double(s.bytes));
    o.insert(QStringLiteral("bytes"), double(s.bytes));
    o.insert(QStringLiteral("size"), humanBytes(s.bytes));
    o.insert(QStringLiteral("disk_write_kbps"), m_app->recordingDiskWriteKbps());
    const QStorageInfo storage(st.recordingsDir);
    const qint64 freeBytes = storage.isValid() ? storage.bytesAvailable() : -1;
    o.insert(QStringLiteral("disk_free_bytes"), double(freeBytes));
    o.insert(QStringLiteral("disk_free"), freeBytes >= 0 ? humanBytes(freeBytes) : QStringLiteral("unknown"));
    o.insert(QStringLiteral("estimated_remaining_seconds"), m_app->recordingRemainingSeconds());
    o.insert(QStringLiteral("paused"), m_app->recordingPaused());
    o.insert(QStringLiteral("container"), st.container);
    o.insert(QStringLiteral("destination"), st.recordingsDir);
    o.insert(QStringLiteral("encoder"), s.encoder.isEmpty() ? m_app->recordingEncoder() : s.encoder);
    o.insert(QStringLiteral("dropped_frames"), s.droppedFrames);
    o.insert(QStringLiteral("pixel_format"), s.pixelFormat);
    o.insert(QStringLiteral("note"), sanitizeText(s.note));
    o.insert(QStringLiteral("error"), sanitizeText(error));
    o.insert(QStringLiteral("error_kind"), m_app->recordingErrorKind().isEmpty() ? s.errorKind
                                                                               : m_app->recordingErrorKind());
    o.insert(QStringLiteral("streaming_active"), m_app->isStreaming());
    return o;
}

QJsonObject Control::recordingSettingsJson() const
{
    const AppSettings s = m_app->appSettings();
    // Configuration only: free-space counters, disk usage and recording/streaming
    // state live in recordingStatusJson() so settings stay stable while outputs run.
    QJsonObject storageObj;
    storageObj.insert(QStringLiteral("destination"), s.recordingsDir);
    storageObj.insert(QStringLiteral("container"), s.container);
    storageObj.insert(QStringLiteral("mp4_copy"), s.container == QStringLiteral("mp4"));
    storageObj.insert(QStringLiteral("remux_to_mp4"), s.remuxToMp4);
    storageObj.insert(QStringLiteral("filename_template"), s.filenameTemplate);
    storageObj.insert(QStringLiteral("date_format"), s.dateFormat);
    storageObj.insert(QStringLiteral("time_format"), s.timeFormat);
    // filename_example includes the current clock time and stays in
    // recording://storage, not in the stable settings snapshot.
    storageObj.insert(QStringLiteral("low_space_warning_gb"), s.lowSpaceWarningGb);
    storageObj.insert(QStringLiteral("auto_cleanup"), s.autoCleanup);
    storageObj.insert(QStringLiteral("cleanup_keep_days"), s.cleanupKeepDays);
    QJsonObject o;
    o.insert(QStringLiteral("video"), videoJson(s.recordingVideo));
    o.insert(QStringLiteral("source"), sourceJson(s.recordingSource));
    o.insert(QStringLiteral("audio"), audioJson(s.recordingAudio, true));
    o.insert(QStringLiteral("mix"), mixJson(s.recordingAudio));
    o.insert(QStringLiteral("storage"), storageObj);
    o.insert(QStringLiteral("destination"), s.recordingsDir);
    o.insert(QStringLiteral("container"), s.container);
    o.insert(QStringLiteral("mp4_copy"), s.container == QStringLiteral("mp4"));
    o.insert(QStringLiteral("filename_template"), s.filenameTemplate);
    return o;
}

QJsonObject Control::recordingErrorsJson() const
{
    QJsonArray entries;
    for (const QVariant &v : m_app->recordingErrors()) {
        QVariantMap m = v.toMap();
        m[QStringLiteral("message")] = sanitizeText(m.value(QStringLiteral("message")).toString());
        entries.append(QJsonObject::fromVariantMap(m));
    }
    QJsonObject o;
    o.insert(QStringLiteral("output"), QStringLiteral("recording"));
    o.insert(QStringLiteral("last_error"), sanitizeText(m_app->recordingError()));
    o.insert(QStringLiteral("last_error_kind"), m_app->recordingErrorKind());
    o.insert(QStringLiteral("count"), entries.size());
    o.insert(QStringLiteral("entries"), entries);
    return o;
}

QJsonObject Control::outputStatusJson() const
{
    const QJsonObject recording = recordingStatusJson();
    const QJsonObject streaming = streamStatusJson();
    QJsonArray active;
    if (m_app->isRecording())
        active.append(QStringLiteral("recording"));
    if (m_app->isStreaming())
        active.append(QStringLiteral("streaming"));
    QJsonObject capture;
    capture.insert(QStringLiteral("running"), m_app->previewActive());
    capture.insert(QStringLiteral("source"), m_app->captureLabel());
    capture.insert(QStringLiteral("width"), m_app->captureWidth());
    capture.insert(QStringLiteral("height"), m_app->captureHeight());
    capture.insert(QStringLiteral("fps"), m_app->captureFps());
    capture.insert(QStringLiteral("warning"), m_app->layoutWarning());
    QJsonObject o;
    o.insert(QStringLiteral("recording"), recording);
    o.insert(QStringLiteral("streaming"), streaming);
    o.insert(QStringLiteral("capture"), capture);
    o.insert(QStringLiteral("recording_active"), m_app->isRecording());
    o.insert(QStringLiteral("streaming_active"), m_app->isStreaming());
    o.insert(QStringLiteral("stream_reconnecting"), m_app->streamReconnecting());
    o.insert(QStringLiteral("both_active"), m_app->isRecording() && m_app->isStreaming());
    o.insert(QStringLiteral("active_outputs"), active);
    o.insert(QStringLiteral("isolated"), true);
    o.insert(QStringLiteral("note"), QStringLiteral("Recording and streaming status and counters are reported separately. "
                                                     "No shared counter is shown."));
    return o;
}

QJsonObject Control::outputStatisticsJson() const
{
    const QJsonObject recording = recordingStatusJson();
    const QJsonObject streaming = streamStatisticsJson();
    const MediaSession::Stats rs = m_app->recordingStats();
    const MediaSession::Stats ss = m_app->streamStats();
    const int rDropped = rs.droppedFrames;
    const int rTotal = rs.encodedFrames + rDropped;
    const int sDropped = ss.droppedFrames;
    const int sTotal = ss.encodedFrames + sDropped;
    QJsonObject recStats = recording;
    recStats.insert(QStringLiteral("dropped_percent"), rTotal > 0 ? double(rDropped) * 100.0 / rTotal : 0.0);
    recStats.insert(QStringLiteral("parts"), rs.parts);
    QJsonObject o;
    o.insert(QStringLiteral("recording"), recStats);
    o.insert(QStringLiteral("streaming"), streaming);
    o.insert(QStringLiteral("recording_active"), m_app->isRecording());
    o.insert(QStringLiteral("streaming_active"), m_app->isStreaming());
    o.insert(QStringLiteral("both_active"), m_app->isRecording() && m_app->isStreaming());
    o.insert(QStringLiteral("dropped_percent"), QJsonObject{{QStringLiteral("recording"), rTotal > 0 ? double(rDropped) * 100.0 / rTotal : 0.0},
                                                            {QStringLiteral("streaming"), sTotal > 0 ? double(sDropped) * 100.0 / sTotal : 0.0}});
    o.insert(QStringLiteral("note"), QStringLiteral("Each output has its own counters. The dropped_percent object keeps the two values separate."));
    return o;
}

QJsonObject Control::outputErrorsJson() const
{
    const QJsonObject rec = recordingErrorsJson();
    const QJsonObject stream = streamErrorsJson();
    QJsonObject o;
    o.insert(QStringLiteral("recording"), rec);
    o.insert(QStringLiteral("streaming"), stream);
    o.insert(QStringLiteral("recording_count"), rec.value(QStringLiteral("count")).toInt());
    o.insert(QStringLiteral("streaming_count"), stream.value(QStringLiteral("count")).toInt());
    o.insert(QStringLiteral("separate"), true);
    return o;
}

QJsonObject Control::resourceUsageJson() const
{
    SystemMonitor *m = m_app->monitor();
    m->pollNow();
    const AppSettings settings = m_app->appSettings();
    const MediaSession::Stats rs = m_app->recordingStats();
    const MediaSession::Stats ss = m_app->streamStats();
    const QStorageInfo storage(settings.recordingsDir);
    const qint64 freeBytes = storage.isValid() ? storage.bytesAvailable() : -1;
    QJsonObject cpu{{QStringLiteral("percent"), m->cpuPercent()}};
    QJsonObject memory{{QStringLiteral("percent"), m->memoryPercent()},
                       {QStringLiteral("used_mb"), double(m->memoryUsedMb())},
                       {QStringLiteral("total_mb"), double(m->memoryTotalMb())}};
    QJsonObject gpu;
    gpu.insert(QStringLiteral("available"), m->gpuAvailable());
    gpu.insert(QStringLiteral("name"), m->gpuName());
    gpu.insert(QStringLiteral("driver"), m->gpuDriver());
    gpu.insert(QStringLiteral("percent"), m->gpuPercent());
    gpu.insert(QStringLiteral("memory_used_mb"), m->gpuMemoryUsedMb());
    gpu.insert(QStringLiteral("memory_total_mb"), m->gpuMemoryTotalMb());
    gpu.insert(QStringLiteral("memory_percent"), m->gpuMemoryTotalMb() > 0
                  ? double(m->gpuMemoryUsedMb()) * 100.0 / double(m->gpuMemoryTotalMb()) : 0.0);
    gpu.insert(QStringLiteral("temperature_c"), m->gpuTempC());
    gpu.insert(QStringLiteral("encoder_percent"), m->gpuAvailable() ? m->gpuEncoderPercent() : -1);
    gpu.insert(QStringLiteral("encoder_utilization_available"), m->gpuAvailable() && m->gpuEncoderPercent() >= 0);
    QJsonObject capture;
    capture.insert(QStringLiteral("running"), m_app->previewActive());
    capture.insert(QStringLiteral("fps"), m_app->captureFps());
    capture.insert(QStringLiteral("width"), m_app->captureWidth());
    capture.insert(QStringLiteral("height"), m_app->captureHeight());
    capture.insert(QStringLiteral("source"), m_app->captureLabel());
    QJsonObject disk;
    disk.insert(QStringLiteral("path"), settings.recordingsDir);
    disk.insert(QStringLiteral("free_bytes"), double(freeBytes));
    disk.insert(QStringLiteral("free"), freeBytes >= 0 ? humanBytes(freeBytes) : QStringLiteral("unknown"));
    disk.insert(QStringLiteral("total_bytes"), double(storage.isValid() ? storage.bytesTotal() : 0));
    disk.insert(QStringLiteral("writable"), storage.isValid() && !storage.isReadOnly()
                                                   && QFileInfo(settings.recordingsDir).isWritable());
    disk.insert(QStringLiteral("write_kbps"), m_app->recordingDiskWriteKbps());
    disk.insert(QStringLiteral("estimated_recording_remaining_seconds"), m_app->recordingRemainingSeconds());
    QJsonObject recording;
    recording.insert(QStringLiteral("active"), m_app->isRecording());
    recording.insert(QStringLiteral("fps"), rs.fps);
    recording.insert(QStringLiteral("kbps"), rs.totalKbps > 0 ? rs.totalKbps : rs.videoKbps);
    recording.insert(QStringLiteral("dropped_frames"), rs.droppedFrames);
    recording.insert(QStringLiteral("encoder"), rs.encoder);
    QJsonObject streaming;
    streaming.insert(QStringLiteral("active"), m_app->isStreaming());
    streaming.insert(QStringLiteral("fps"), ss.fps);
    streaming.insert(QStringLiteral("kbps"), ss.totalKbps);
    streaming.insert(QStringLiteral("dropped_frames"), ss.droppedFrames);
    streaming.insert(QStringLiteral("network_dropped_frames"), ss.networkDroppedFrames);
    streaming.insert(QStringLiteral("encoder_lag_frames"), ss.encoderLagFrames);
    streaming.insert(QStringLiteral("upload_kbps"), ss.uploadKbps);
    streaming.insert(QStringLiteral("target_kbps"), ss.targetKbps);
    streaming.insert(QStringLiteral("stability"), ss.networkStability);
    streaming.insert(QStringLiteral("encoder"), ss.encoder);
    QJsonObject network{{QStringLiteral("upload_kbps"), ss.uploadKbps},
                        {QStringLiteral("target_kbps"), ss.targetKbps},
                        {QStringLiteral("stability"), ss.networkStability}};
    QJsonObject outputs{{QStringLiteral("recording_active"), m_app->isRecording()},
                        {QStringLiteral("streaming_active"), m_app->isStreaming()},
                        {QStringLiteral("both_active"), m_app->isRecording() && m_app->isStreaming()}};
    QJsonObject o;
    o.insert(QStringLiteral("cpu"), cpu);
    o.insert(QStringLiteral("memory"), memory);
    o.insert(QStringLiteral("gpu"), gpu);
    o.insert(QStringLiteral("capture"), capture);
    o.insert(QStringLiteral("disk"), disk);
    o.insert(QStringLiteral("recording"), recording);
    o.insert(QStringLiteral("streaming"), streaming);
    o.insert(QStringLiteral("network"), network);
    o.insert(QStringLiteral("outputs"), outputs);
    o.insert(QStringLiteral("assessment"), QJsonObject::fromVariantMap(m_app->assessOutputsFor(settings, false)));
    o.insert(QStringLiteral("note"), QStringLiteral("GPU encoder utilization needs NVML; -1 means unavailable. "
                                                     "Recording and streaming counters are independent."));
    return o;
}

QJsonObject Control::encoderStatusJson() const
{
    const HardwareCaps &caps = HardwareCaps::cached();
    const AppSettings settings = m_app->appSettings();
    const MediaSession::Stats rs = m_app->recordingStats();
    const MediaSession::Stats ss = m_app->streamStats();
    SystemMonitor *mon = m_app->monitor();
    auto encoderInfo = [&caps](const VideoSettings &v, const MediaSession::Stats &s, bool active) {
        const QString planned = caps.encoderLabel(v.codec);
        const QString actual = s.encoder.isEmpty() ? planned : s.encoder;
        QJsonObject e;
        e.insert(QStringLiteral("active"), active);
        e.insert(QStringLiteral("encoder"), actual);
        e.insert(QStringLiteral("planned_encoder"), planned);
        e.insert(QStringLiteral("hardware"), actual.contains(QStringLiteral("nvenc"), Qt::CaseInsensitive));
        e.insert(QStringLiteral("codec"), codecKey(v.codec));
        e.insert(QStringLiteral("encoder_preference"), encoderKey(v.encoder));
        e.insert(QStringLiteral("width"), s.size.isValid() ? s.size.width() : v.width);
        e.insert(QStringLiteral("height"), s.size.isValid() ? s.size.height() : v.height);
        e.insert(QStringLiteral("configured_fps"), v.fps);
        e.insert(QStringLiteral("fps"), s.fps);
        e.insert(QStringLiteral("encode_ms"), s.encodeMs);
        e.insert(QStringLiteral("dropped_frames"), s.droppedFrames);
        e.insert(QStringLiteral("encoder_lag_frames"), active ? s.encoderLagFrames : 0);
        e.insert(QStringLiteral("pixel_format"), s.pixelFormat);
        e.insert(QStringLiteral("requested_size"), QJsonObject{{QStringLiteral("width"), v.width},
                                                               {QStringLiteral("height"), v.height}});
        e.insert(QStringLiteral("ten_bit"), v.tenBit);
        e.insert(QStringLiteral("quality"), qualityKey(v.quality));
        e.insert(QStringLiteral("bitrate_mode"), modeKey(v.mode));
        return e;
    };
    QJsonObject rec = encoderInfo(settings.recordingVideo, rs, m_app->isRecording());
    rec.insert(QStringLiteral("hardware_setting"), caps.hardwareAvailable(settings.recordingVideo.codec));
    QJsonObject stream = encoderInfo(settings.streamingVideo, ss, m_app->isStreaming());
    stream.insert(QStringLiteral("hardware_setting"), caps.hardwareAvailable(settings.streamingVideo.codec));
    stream.insert(QStringLiteral("network_dropped_frames"), ss.networkDroppedFrames);
    return QJsonObject{
        {QStringLiteral("caps_ready"), m_app->capsReady()},
        {QStringLiteral("engine"), m_app->engineSummary()},
        {QStringLiteral("gpu"), QJsonObject{{QStringLiteral("name"), caps.gpuName},
                                          {QStringLiteral("driver"), caps.driverVersion},
                                          {QStringLiteral("encoder_utilization_percent"), mon->gpuAvailable() ? mon->gpuEncoderPercent() : -1},
                                          {QStringLiteral("encoder_utilization_available"), mon->gpuAvailable() && mon->gpuEncoderPercent() >= 0}}},
        {QStringLiteral("capabilities"), QJsonObject{{QStringLiteral("nvenc_h264"), caps.nvencH264},
                                                     {QStringLiteral("nvenc_hevc"), caps.nvencHevc},
                                                     {QStringLiteral("nvenc_hevc_10bit"), caps.nvencHevc10},
                                                     {QStringLiteral("nvenc_hevc_4k120"), caps.nvencHevc4k120},
                                                     {QStringLiteral("x264"), caps.x264},
                                                     {QStringLiteral("x265"), caps.x265},
                                                     {QStringLiteral("x265_10bit"), caps.x265TenBit},
                                                     {QStringLiteral("vaapi_probe_h264"), caps.vaapiH264},
                                                     {QStringLiteral("vaapi_probe_hevc"), caps.vaapiHevc}}},
        {QStringLiteral("recording"), rec},
        {QStringLiteral("streaming"), stream},
        {QStringLiteral("independent_sessions"), true}};
}

QJsonObject Control::outputProfilesJson() const
{
    const AppSettings settings = m_app->appSettings();
    auto recEntry = [this](const VideoPreset &p, bool builtin) {
        return QJsonObject{{QStringLiteral("id"), p.id},
                           {QStringLiteral("name"), p.name},
                           {QStringLiteral("note"), p.note},
                           {QStringLiteral("builtin"), builtin},
                           {QStringLiteral("kind"), QStringLiteral("recording")},
                           {QStringLiteral("video"), videoJson(p.video)}};
    };
    auto streamEntry = [this](const VideoPreset &p, bool builtin) {
        return QJsonObject{{QStringLiteral("id"), p.id},
                           {QStringLiteral("name"), p.name},
                           {QStringLiteral("note"), p.note},
                           {QStringLiteral("builtin"), builtin},
                           {QStringLiteral("kind"), QStringLiteral("streaming")},
                           {QStringLiteral("video"), videoJson(p.video)}};
    };
    QJsonArray recording;
    for (const VideoPreset &p : builtInRecordingProfiles())
        recording.append(recEntry(p, true));
    for (const VideoPreset &p : builtInVideoPresets())
        recording.append(recEntry(p, true));
    for (const VideoPreset &p : settings.customPresets)
        recording.append(recEntry(p, false));
    QJsonArray streaming;
    for (const VideoPreset &p : builtInStreamPresets())
        streaming.append(streamEntry(p, true));
    for (const VideoPreset &p : settings.customStreamPresets)
        streaming.append(streamEntry(p, false));
    QJsonArray combined;
    for (const CombinedProfile &p : builtInCombinedProfiles()) {
        QJsonObject o;
        o.insert(QStringLiteral("id"), p.id);
        o.insert(QStringLiteral("name"), p.name);
        o.insert(QStringLiteral("note"), p.note);
        o.insert(QStringLiteral("builtin"), true);
        o.insert(QStringLiteral("kind"), QStringLiteral("combined"));
        o.insert(QStringLiteral("recording_profile"), p.recordingProfileId);
        o.insert(QStringLiteral("streaming_profile"), p.streamingProfileId);
        o.insert(QStringLiteral("configure_audio"), p.configureAudio);
        o.insert(QStringLiteral("desktop_audio_enabled"), p.desktopAudioEnabled);
        o.insert(QStringLiteral("recording_apps_included"), QJsonArray::fromStringList(p.recordingAppsIncluded));
        o.insert(QStringLiteral("recording_apps_excluded"), QJsonArray::fromStringList(p.recordingAppsExcluded));
        o.insert(QStringLiteral("streaming_apps_included"), QJsonArray::fromStringList(p.streamingAppsIncluded));
        o.insert(QStringLiteral("streaming_apps_excluded"), QJsonArray::fromStringList(p.streamingAppsExcluded));
        combined.append(o);
    }
    QJsonArray userCombined;
    for (const QJsonValue &v : userProfiles()) {
        const QJsonObject p = v.toObject();
        const QJsonObject stored = p.value(QStringLiteral("settings")).toObject();
        QJsonObject o;
        o.insert(QStringLiteral("id"), p.value(QStringLiteral("name")).toString());
        o.insert(QStringLiteral("name"), p.value(QStringLiteral("name")).toString());
        o.insert(QStringLiteral("note"), p.value(QStringLiteral("description")).toString());
        o.insert(QStringLiteral("builtin"), false);
        o.insert(QStringLiteral("kind"), QStringLiteral("combined"));
        o.insert(QStringLiteral("user_profile"), true);
        if (stored.contains(QStringLiteral("recording_video")))
            o.insert(QStringLiteral("recording_video"), stored.value(QStringLiteral("recording_video")));
        if (stored.contains(QStringLiteral("streaming_video")))
            o.insert(QStringLiteral("streaming_video"), stored.value(QStringLiteral("streaming_video")));
        userCombined.append(o);
    }
    for (const QJsonValue &v : userCombined)
        combined.append(v);
    return QJsonObject{{QStringLiteral("recording_profiles"), recording},
                       {QStringLiteral("streaming_profiles"), streaming},
                       {QStringLiteral("combined_profiles"), combined},
                       {QStringLiteral("recording_active"), m_app->isRecording()},
                       {QStringLiteral("streaming_active"), m_app->isStreaming()}};
}

QJsonObject Control::outputDiagnosticsJson() const
{
    const AppSettings settings = m_app->appSettings();
    QJsonObject o;
    o.insert(QStringLiteral("version"), m_app->version());
    o.insert(QStringLiteral("caps_ready"), m_app->capsReady());
    o.insert(QStringLiteral("engine"), m_app->engineSummary());
    o.insert(QStringLiteral("status"), outputStatusJson());
    o.insert(QStringLiteral("statistics"), outputStatisticsJson());
    o.insert(QStringLiteral("resources"), resourceUsageJson());
    o.insert(QStringLiteral("encoder"), encoderStatusJson());
    o.insert(QStringLiteral("feasibility"), QJsonObject::fromVariantMap(m_app->assessOutputsFor(settings, false)));
    o.insert(QStringLiteral("errors"), outputErrorsJson());
    o.insert(QStringLiteral("recording_settings"), recordingSettingsJson());
    o.insert(QStringLiteral("streaming_settings"), streamJson());
    o.insert(QStringLiteral("profiles"), QJsonObject{{QStringLiteral("available"), true}});
    o.insert(QStringLiteral("capture"), statusJson().value(QStringLiteral("capture")));
    o.insert(QStringLiteral("recovery_count"), m_app->recoveryCount());
    o.insert(QStringLiteral("layout_warning"), m_app->layoutWarning());
    o.insert(QStringLiteral("limits"), QJsonArray{
        QStringLiteral("One shared capture feeds both outputs; a running capture must at least match the "
                       "resolution and FPS of an output added later."),
        QStringLiteral("AMF and Intel QSV encoding are not implemented; VAAPI is probe-only."),
        QStringLiteral("Streaming uses RTMP/RTMPS. Real provider broadcasts are not tested without authorized credentials."),
        QStringLiteral("Resource estimates cannot promise sustained real-time performance for a combination.")});
    return o;
}

QJsonObject Control::outputRecordingResourceJson() const
{
    return QJsonObject{{QStringLiteral("status"), recordingStatusJson()},
                       {QStringLiteral("settings"), recordingSettingsJson()}};
}

QJsonObject Control::outputStreamingResourceJson() const
{
    return QJsonObject{{QStringLiteral("status"), streamStatusJson()},
                       {QStringLiteral("settings"), streamJson()}};
}

bool Control::applyCombinedProfileByName(const QString &name, QString *error)
{
    if (findCombinedProfile(name)) {
        const QVariantMap result = m_app->applyCombinedProfile(name);
        if (!result.value(QStringLiteral("ok")).toBool()) {
            if (error)
                *error = result.value(QStringLiteral("error")).toString();
            return false;
        }
        m_store.insert(QStringLiteral("active_profile"), name);
        saveStore(nullptr);
        emit changed();
        return true;
    }
    if (!userProfile(name).isEmpty())
        return activateProfile(name, error);
    if (error)
        *error = QStringLiteral("Combined profile not found: %1").arg(name);
    return false;
}

QJsonObject Control::streamAudioJson() const
{
    const AudioProfile &a = m_app->appSettings().streamingAudio;
    QJsonObject o;
    o.insert(QStringLiteral("mix"), mixJson(a));
    o.insert(QStringLiteral("audio"), audioJson(a, false));
    o.insert(QStringLiteral("apps"), appsJson());
    o.insert(QStringLiteral("levels"), QJsonObject{
        {QStringLiteral("mic"), m_app->streamingMicLevel()},
        {QStringLiteral("desktop"), m_app->streamingDesktopLevel()},
        {QStringLiteral("applications"), m_app->streamingAppsLevel()}});
    o.insert(QStringLiteral("audio_active"), m_app->streamAudioActive());
    o.insert(QStringLiteral("codec"), a.audioCodec);
    o.insert(QStringLiteral("sample_rate"), a.audioSampleRate);
    o.insert(QStringLiteral("channels"), a.audioChannels);
    o.insert(QStringLiteral("bitrate_kbps"), a.audioBitrateKbps);
    o.insert(QStringLiteral("active"), m_app->isStreaming());
    return o;
}

QJsonObject Control::streamCapabilitiesJson() const
{
    const HardwareCaps &caps = HardwareCaps::cached();
    const StreamSettings &st = m_app->appSettings().stream;
    const StreamDestination *dest = activeStreamDestination(st);
    const bool h264 = caps.usableHardware(Codec::H264) || caps.softwareAvailable(Codec::H264);
    const bool hevc = caps.usableHardware(Codec::HEVC) || caps.softwareAvailable(Codec::HEVC);
    const bool hevcDest = dest && dest->supportsHevc;
    QJsonObject o = QJsonObject::fromVariantMap(m_app->caps());
    o.insert(QStringLiteral("caps_ready"), m_app->capsReady());
    o.insert(QStringLiteral("engine"), m_app->engineSummary());
    o.insert(QStringLiteral("h264_available"), h264);
    o.insert(QStringLiteral("hevc_available"), hevc);
    o.insert(QStringLiteral("hevc_destination_supported"), hevcDest);
    o.insert(QStringLiteral("hevc_streaming_available"), hevc && hevcDest);
    o.insert(QStringLiteral("ten_bit_streaming_available"), hevc && hevcDest
                                                               && (caps.tenBitAvailable(Codec::HEVC)
                                                                   || caps.softwareTenBitAvailable(Codec::HEVC)));
    o.insert(QStringLiteral("hardware_encoder"), caps.hardwareAvailable(Codec::H264) || caps.hardwareAvailable(Codec::HEVC));
    o.insert(QStringLiteral("hardware_h264"), caps.hardwareAvailable(Codec::H264));
    o.insert(QStringLiteral("hardware_hevc"), caps.hardwareAvailable(Codec::HEVC));
    o.insert(QStringLiteral("h264_4k60"), caps.hardwareAvailable(Codec::H264));
    o.insert(QStringLiteral("hevc_4k60"), caps.hardwareAvailable(Codec::HEVC));
    o.insert(QStringLiteral("destination_max_kbps"), StreamSupport::providerMaxFor(st));
    o.insert(QStringLiteral("bitrate_modes"), QJsonArray{QStringLiteral("auto"), QStringLiteral("cbr"), QStringLiteral("vbr")});
    o.insert(QStringLiteral("vbr_note"), QStringLiteral("Most RTMP destinations recommend or require constant bitrate; VBR may be rejected or exceed upload limits."));
    o.insert(QStringLiteral("active_encoder"), m_app->streamEncoder());
    QJsonArray codecs;
    codecs.append(QJsonObject{{QStringLiteral("codec"), QStringLiteral("h264")},
                              {QStringLiteral("available"), h264},
                              {QStringLiteral("hardware"), caps.hardwareAvailable(Codec::H264)},
                              {QStringLiteral("destination_supported"), true}});
    codecs.append(QJsonObject{{QStringLiteral("codec"), QStringLiteral("hevc")},
                              {QStringLiteral("available"), hevc && hevcDest},
                              {QStringLiteral("hardware"), caps.hardwareAvailable(Codec::HEVC)},
                              {QStringLiteral("destination_supported"), hevcDest},
                              {QStringLiteral("reason"), hevcDest ? QString()
                                  : QStringLiteral("YouTube and Twitch RTMP ingest do not accept HEVC. Use H.264, or enable Enhanced RTMP HEVC for a custom server.")}});
    o.insert(QStringLiteral("codecs"), codecs);
    o.insert(QStringLiteral("presets"), QJsonArray::fromVariantList(m_app->streamPresets()));
    return o;
}

QJsonObject Control::vrJson() const
{
    const VrSettings &v = m_app->appSettings().vr;
    QJsonObject o = QJsonObject::fromVariantMap(m_app->vrStatusMap());
    o.insert(QStringLiteral("active"), m_app->vrActive());
    o.insert(QStringLiteral("status"), m_app->vrStatusText());
    o.insert(QStringLiteral("runtime"), m_app->vrRuntime());
    o.insert(QStringLiteral("processes"), m_app->vrProcesses());
    o.insert(QStringLiteral("eye_buffer_supported"), m_app->eyeBufferSupported());
    o.insert(QStringLiteral("eye_buffer_note"), m_app->eyeBufferNote());
    o.insert(QStringLiteral("enabled"), v.enabled);
    o.insert(QStringLiteral("auto_switch"), v.autoSwitch);
    o.insert(QStringLiteral("profile_name"), v.profileName);
    o.insert(QStringLiteral("active_profile_id"), v.activeProfileId);
    o.insert(QStringLiteral("capture_mode"), v.captureMode);
    o.insert(QStringLiteral("source_configured"), v.sourceConfigured);
    o.insert(QStringLiteral("stop_on_session_end"), v.stopOnSessionEnd);
    o.insert(QStringLiteral("auto_recover_capture"), v.autoRecoverCapture);
    o.insert(QStringLiteral("record_mirror_while_streaming"), v.recordMirrorWhileStreaming);
    o.insert(QStringLiteral("mirror"), sourceJson(v.mirror));
    o.insert(QStringLiteral("video"), videoJson(v.video));
    o.insert(QStringLiteral("capture_settings"), videoJson(v.video));
    o.insert(QStringLiteral("audio_flags"), QJsonObject{
        {QStringLiteral("game_audio_recording"), v.gameAudioRecording},
        {QStringLiteral("game_audio_streaming"), v.gameAudioStreaming},
        {QStringLiteral("headset_mic_recording"), v.headsetMicRecording},
        {QStringLiteral("headset_mic_streaming"), v.headsetMicStreaming},
        {QStringLiteral("virtual_speaker_recording"), v.virtualSpeakerRecording},
        {QStringLiteral("virtual_speaker_streaming"), v.virtualSpeakerStreaming}});
    QJsonArray profiles;
    for (const QVariant &pv : m_app->vrProfiles())
        profiles.append(QJsonObject::fromVariantMap(pv.toMap()));
    o.insert(QStringLiteral("profiles"), profiles);
    return o;
}

QJsonObject Control::settingsJson() const
{
    return redactSettings(m_app->appSettings().toJson());
}

QJsonObject Control::statusJson() const
{
    const AppSettings s = m_app->appSettings();
    QJsonObject o;
    o.insert(QStringLiteral("app"), QStringLiteral("Nebula"));
    o.insert(QStringLiteral("version"), m_app->version());
    o.insert(QStringLiteral("recording"), m_app->isRecording());
    o.insert(QStringLiteral("recording_paused"), m_app->recordingPaused());
    o.insert(QStringLiteral("streaming"), m_app->isStreaming());
    o.insert(QStringLiteral("busy"), m_app->isBusy());
    o.insert(QStringLiteral("message"), sanitizeText(m_app->message()));
    o.insert(QStringLiteral("message_kind"), m_app->messageKind());
    o.insert(QStringLiteral("destination"), s.recordingsDir);
    o.insert(QStringLiteral("permissions"), permissionName(m_permission));
    o.insert(QStringLiteral("trusted"), m_trusted);
    o.insert(QStringLiteral("client"), QStringLiteral("%1 %2").arg(m_clientName, m_clientVersion).trimmed());

    QJsonObject capture;
    capture.insert(QStringLiteral("running"), m_app->previewActive());
    capture.insert(QStringLiteral("source"), m_app->captureLabel());
    capture.insert(QStringLiteral("kind"), m_app->sourceKindLabel());
    capture.insert(QStringLiteral("detail"), m_app->captureDetail());
    capture.insert(QStringLiteral("width"), m_app->captureWidth());
    capture.insert(QStringLiteral("height"), m_app->captureHeight());
    capture.insert(QStringLiteral("fps"), m_app->captureFps());
    capture.insert(QStringLiteral("layout_warning"), m_app->layoutWarning());
    o.insert(QStringLiteral("capture"), capture);

    QJsonObject recording = recordingStatusJson();
    recording.insert(QStringLiteral("note"), sanitizeText(recording.value(QStringLiteral("note")).toString()));
    const QJsonObject stream = streamStatusJson();
    o.insert(QStringLiteral("recording_status"), recording);
    o.insert(QStringLiteral("stream_status"), stream);
    return o;
}

QJsonObject Control::systemJson() const
{
    SystemMonitor *m = m_app->monitor();
    m->pollNow();
    QJsonObject cpu;
    cpu.insert(QStringLiteral("percent"), m->cpuPercent());
    QJsonObject mem;
    mem.insert(QStringLiteral("percent"), m->memoryPercent());
    mem.insert(QStringLiteral("used_mb"), double(m->memoryUsedMb()));
    mem.insert(QStringLiteral("total_mb"), double(m->memoryTotalMb()));
    QJsonObject gpu;
    gpu.insert(QStringLiteral("available"), m->gpuAvailable());
    gpu.insert(QStringLiteral("name"), m->gpuName());
    gpu.insert(QStringLiteral("driver"), m->gpuDriver());
    gpu.insert(QStringLiteral("percent"), m->gpuPercent());
    gpu.insert(QStringLiteral("memory_used_mb"), m->gpuMemoryUsedMb());
    gpu.insert(QStringLiteral("memory_total_mb"), m->gpuMemoryTotalMb());
    gpu.insert(QStringLiteral("temperature_c"), m->gpuTempC());
    gpu.insert(QStringLiteral("encoder_percent"), m->gpuAvailable() ? m->gpuEncoderPercent() : -1);
    gpu.insert(QStringLiteral("encoder_utilization_available"), m->gpuAvailable() && m->gpuEncoderPercent() >= 0);
    QJsonObject disk;
    const QStorageInfo storage(m_app->recordingsDir());
    disk.insert(QStringLiteral("path"), m_app->recordingsDir());
    disk.insert(QStringLiteral("free_bytes"), double(storage.bytesAvailable()));
    disk.insert(QStringLiteral("free"), humanBytes(storage.bytesAvailable()));
    disk.insert(QStringLiteral("total_bytes"), double(storage.bytesTotal()));
    disk.insert(QStringLiteral("writable"), storage.isReadOnly() == false && storage.isValid());
    QJsonObject o;
    o.insert(QStringLiteral("cpu"), cpu);
    o.insert(QStringLiteral("memory"), mem);
    o.insert(QStringLiteral("gpu"), gpu);
    o.insert(QStringLiteral("disk"), disk);
    o.insert(QStringLiteral("recording_fps"), m_app->recordingFps().toDouble());
    o.insert(QStringLiteral("recording_kbps"),
             m_app->recordingStats().videoKbps);
    o.insert(QStringLiteral("dropped_frames"), m_app->recordingDropped());
    o.insert(QStringLiteral("stream_dropped_frames"), m_app->streamDropped());
    return o;
}

QJsonObject Control::diagnosticsJson() const
{
    QJsonObject o;
    o.insert(QStringLiteral("version"), m_app->version());
    o.insert(QStringLiteral("capabilities"), QJsonObject::fromVariantMap(m_app->caps()));
    o.insert(QStringLiteral("caps_ready"), m_app->capsReady());
    o.insert(QStringLiteral("engine"), m_app->engineSummary());
    o.insert(QStringLiteral("recording"), m_app->isRecording());
    o.insert(QStringLiteral("streaming"), m_app->isStreaming());
    o.insert(QStringLiteral("capture"), statusJson().value(QStringLiteral("capture")));
    o.insert(QStringLiteral("recovery_count"), m_app->recoveryCount());
    o.insert(QStringLiteral("layout_warning"), m_app->layoutWarning());
    o.insert(QStringLiteral("last_message"), sanitizeText(m_app->message()));
    o.insert(QStringLiteral("config"), m_app->general()->configPath());
    o.insert(QStringLiteral("log"), m_app->general()->logPath());
    o.insert(QStringLiteral("recordings"), m_app->recordingsDir());
    o.insert(QStringLiteral("audio_channels"), m_app->audioChannelCount());
    o.insert(QStringLiteral("mic_devices"), m_app->micDevices().size());
    o.insert(QStringLiteral("sink_devices"), m_app->sinkDevices().size());
    o.insert(QStringLiteral("vr"), vrJson());
    o.insert(QStringLiteral("mcp"), QJsonObject{{QStringLiteral("permissions"), permissionName(m_permission)},
                                                {QStringLiteral("trusted"), m_trusted},
                                                {QStringLiteral("client"), m_clientName},
                                                {QStringLiteral("client_version"), m_clientVersion}});
    return o;
}

QJsonObject Control::errorsJson(int limit) const
{
    limit = std::clamp(limit, 1, 200);
    QJsonArray entries;
    const QString path = m_app->general()->logPath();
    QFile f(path);
    if (f.open(QIODevice::ReadOnly)) {
        const qint64 size = f.size();
        f.seek(std::max<qint64>(0, size - 256 * 1024));
        const QStringList lines = QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'));
        QStringList selected;
        for (const QString &line : lines) {
            if (line.contains(QStringLiteral("ERROR")) || line.contains(QStringLiteral("WARN")))
                selected.append(line);
        }
        const int start = std::max(0, int(selected.size()) - limit);
        for (int i = start; i < selected.size(); ++i) {
            QJsonObject e;
            const QString line = sanitizeText(selected.at(i));
            int space = line.indexOf(QLatin1Char(' '));
            if (space > 0) {
                e.insert(QStringLiteral("time"), line.left(space));
                e.insert(QStringLiteral("level"),
                         line.contains(QStringLiteral("ERROR")) ? QStringLiteral("error")
                                                                 : QStringLiteral("warning"));
                e.insert(QStringLiteral("message"), line.mid(space + 1).trimmed());
            } else {
                e.insert(QStringLiteral("message"), line);
            }
            entries.append(e);
        }
    }
    QJsonObject o;
    o.insert(QStringLiteral("log"), path);
    o.insert(QStringLiteral("entries"), entries);
    return o;
}

QJsonArray Control::appsJson() const
{
    AudioAppModel *m = m_app->audioApps();
    m->refresh();
    QJsonArray out;
    for (int i = 0; i < m->count(); ++i) {
        const QModelIndex idx = m->index(i, 0);
        QJsonObject o;
        o.insert(QStringLiteral("app"), m->data(idx, AudioAppModel::AppNameRole).toString());
        o.insert(QStringLiteral("app_id"), m->data(idx, AudioAppModel::AppIdRole).toString());
        o.insert(QStringLiteral("node"), m->data(idx, AudioAppModel::NodeRole).toString());
        o.insert(QStringLiteral("display"), m->data(idx, AudioAppModel::DisplayRole).toString());
        o.insert(QStringLiteral("icon"), m->data(idx, AudioAppModel::IconRole).toString());
        o.insert(QStringLiteral("process_id"), m->data(idx, AudioAppModel::ProcessIdRole).toInt());
        o.insert(QStringLiteral("output"), m->data(idx, AudioAppModel::OutputRole).toString());
        o.insert(QStringLiteral("live"), m->data(idx, AudioAppModel::LiveRole).toBool());
        o.insert(QStringLiteral("level"), m->data(idx, AudioAppModel::LevelRole).toDouble());
        QJsonObject rec;
        rec.insert(QStringLiteral("enabled"), m->data(idx, AudioAppModel::RecEnabledRole).toBool());
        rec.insert(QStringLiteral("volume"), m->data(idx, AudioAppModel::RecVolumeRole).toDouble());
        rec.insert(QStringLiteral("muted"), m->data(idx, AudioAppModel::RecMutedRole).toBool());
        o.insert(QStringLiteral("recording"), rec);
        QJsonObject stream;
        stream.insert(QStringLiteral("enabled"),
                      m->data(idx, AudioAppModel::StreamEnabledRole).toBool());
        stream.insert(QStringLiteral("volume"),
                      m->data(idx, AudioAppModel::StreamVolumeRole).toDouble());
        stream.insert(QStringLiteral("muted"), m->data(idx, AudioAppModel::StreamMutedRole).toBool());
        o.insert(QStringLiteral("streaming"), stream);
        out.append(o);
    }
    return out;
}

QJsonObject Control::mixJson(const AudioProfile &a) const
{
    QJsonObject o;
    o.insert(QStringLiteral("mode"), appRoutingModeName(a.appMode));
    o.insert(QStringLiteral("mic"), QJsonObject{{QStringLiteral("enabled"), a.micEnabled},
                                                {QStringLiteral("muted"), a.micMuted},
                                                {QStringLiteral("node"), a.micNode},
                                                {QStringLiteral("label"), a.micLabel},
                                                {QStringLiteral("volume"), a.micVolume},
                                                {QStringLiteral("gain_db"), a.micGainDb},
                                                {QStringLiteral("monitor"), a.micMonitor},
                                                {QStringLiteral("monitor_volume"), a.micMonitorVolume},
                                                {QStringLiteral("noise_suppression"), a.micNoiseSuppression},
                                                {QStringLiteral("noise_gate_enabled"), a.micNoiseGateEnabled},
                                                {QStringLiteral("noise_gate_threshold_db"), a.micNoiseGateThresholdDb},
                                                {QStringLiteral("compressor_enabled"), a.micCompressorEnabled},
                                                {QStringLiteral("compressor_threshold_db"), a.micCompressorThresholdDb},
                                                {QStringLiteral("compressor_ratio"), a.micCompressorRatio},
                                                {QStringLiteral("channel"), a.micChannel}});
    o.insert(QStringLiteral("desktop"), QJsonObject{{QStringLiteral("enabled"), a.desktopEnabled},
                                                    {QStringLiteral("muted"), a.desktopMuted},
                                                    {QStringLiteral("sink"), a.desktopSink},
                                                    {QStringLiteral("volume"), a.desktopVolume}});
    o.insert(QStringLiteral("apps"), QJsonObject{{QStringLiteral("enabled"), a.appsEnabled},
                                                 {QStringLiteral("muted"), a.appsMuted},
                                                 {QStringLiteral("follow_default"), a.appsFollowDefault},
                                                 {QStringLiteral("mode"), appRoutingModeName(a.appMode)},
                                                 {QStringLiteral("volume"), a.appsVolume}});
    o.insert(QStringLiteral("quality"), QJsonObject{{QStringLiteral("codec"), a.audioCodec},
                                                    {QStringLiteral("sample_rate"), a.audioSampleRate},
                                                    {QStringLiteral("channels"), a.audioChannels},
                                                    {QStringLiteral("bitrate_kbps"), a.audioBitrateKbps}});
    QJsonArray apps;
    for (const AppSelection &s : a.apps) {
        QJsonObject e;
        e.insert(QStringLiteral("app"), s.appName);
        e.insert(QStringLiteral("app_id"), s.appId);
        e.insert(QStringLiteral("node"), s.nodeName);
        e.insert(QStringLiteral("enabled"), s.enabled);
        e.insert(QStringLiteral("muted"), s.muted || s.volume <= 0.001);
        e.insert(QStringLiteral("volume"), s.volume);
        apps.append(e);
    }
    o.insert(QStringLiteral("included_applications"), apps);
    return o;
}

// ---------------------------------------------------------------- validation

QString Control::sanitizeText(const QString &text) const
{
    if (text.isEmpty())
        return text;
    QString out = text;
    const StreamSettings &st = m_app->appSettings().stream;
    if (!st.streamKey.isEmpty())
        out.replace(st.streamKey, QStringLiteral("<redacted>"));
    for (const StreamDestination &d : st.destinations)
        if (!d.streamKey.isEmpty())
            out.replace(d.streamKey, QStringLiteral("<redacted>"));
    static const QRegularExpression url(QStringLiteral(R"(rtmps?://[^\s\"']+)"),
                                        QRegularExpression::CaseInsensitiveOption);
    out.replace(url, QStringLiteral("<stream-url>"));
    return out;
}

bool Control::validateVideo(const VideoSettings &v, QString *error) const
{
    auto bad = [error](const QString &m) {
        if (error)
            *error = m;
        return false;
    };
    if (v.width < 16 || v.height < 16 || v.width > 8192 || v.height > 4320)
        return bad(QStringLiteral("Resolution must be between 16x16 and 8192x4320."));
    if ((v.width & 1) || (v.height & 1))
        return bad(QStringLiteral("Width and height must be even numbers."));
    if (v.fps < 1 || v.fps > 240)
        return bad(QStringLiteral("Frame rate must be between 1 and 240 FPS."));
    const QVariantMap caps = m_app->caps();
    if (!m_app->capsReady())
        return bad(QStringLiteral("Hardware capabilities are still being detected. Try again in a moment."));
    if (v.width >= 3840 && v.fps >= 120
        && !caps.value(QStringLiteral("hevc_4k120")).toBool())
        return bad(QStringLiteral("4K 120 FPS needs NVENC HEVC. This machine cannot encode it."));
    const bool h264 = caps.value(QStringLiteral("h264")).toBool()
                      || caps.value(QStringLiteral("x264")).toBool();
    const bool hevc = caps.value(QStringLiteral("hevc")).toBool()
                      || caps.value(QStringLiteral("x265")).toBool();
    if (v.codec == Codec::H264 && !h264)
        return bad(QStringLiteral("H.264 is not available on this machine."));
    if (v.codec == Codec::HEVC && !hevc)
        return bad(QStringLiteral("HEVC is not available on this machine."));
    if (v.tenBit) {
        if (v.codec != Codec::HEVC)
            return bad(QStringLiteral("10-bit colour needs HEVC. Change the codec to HEVC."));
        const bool softwareTenBit = caps.value(QStringLiteral("x265_tenbit")).toBool()
                                    && (v.encoder == EncoderPreference::Software
                                        || (v.encoder == EncoderPreference::Auto
                                            && !caps.value(QStringLiteral("hevc")).toBool()));
        const bool tenBitOk = caps.value(QStringLiteral("tenbit")).toBool() || softwareTenBit;
        if (!tenBitOk)
            return bad(QStringLiteral("No 10-bit HEVC encoder is available for this encoder choice."));
    }
    if (v.encoder == EncoderPreference::Hardware
        && !(v.codec == Codec::H264 ? caps.value(QStringLiteral("h264")).toBool()
                                    : caps.value(QStringLiteral("hevc")).toBool()))
        return bad(QStringLiteral("No hardware encoder for this codec. Use software or auto."));
    if (v.width > 4096 && v.codec == Codec::H264
        && caps.value(QStringLiteral("h264")).toBool())
        return bad(QStringLiteral("NVENC H.264 stops at 4096 px wide. Use HEVC for wider output."));
    if (v.bitrateKbps < 100 || v.bitrateKbps > 100000)
        return bad(QStringLiteral("Bitrate must be between 100 and 100000 kbps."));
    if (v.minBitrateKbps < 0 || v.maxBitrateKbps < 0
        || (v.minBitrateKbps > 0 && v.maxBitrateKbps > 0
            && v.minBitrateKbps > v.maxBitrateKbps))
        return bad(QStringLiteral("Minimum bitrate must not be larger than maximum bitrate."));
    if (v.cropLeft < 0 || v.cropRight < 0 || v.cropTop < 0 || v.cropBottom < 0
        || v.cropLeft > 45 || v.cropRight > 45 || v.cropTop > 45 || v.cropBottom > 45)
        return bad(QStringLiteral("Crop values must be between 0 and 45 percent per edge."));
    if (v.cropLeft + v.cropRight > 90 || v.cropTop + v.cropBottom > 90)
        return bad(QStringLiteral("Crop leaves no visible source area: opposite edges must total at most 90 percent."));
    static const QStringList aspects{"source", "16:9", "16:10", "4:3", "1:1", "21:9"};
    if (!aspects.contains(v.aspectRatio))
        return bad(QStringLiteral("aspect_ratio must be source, 16:9, 16:10, 4:3, 1:1 or 21:9."));
    if (v.keyframeSeconds < 1 || v.keyframeSeconds > 10)
        return bad(QStringLiteral("Keyframe interval must be between 1 and 10 seconds."));
    if (v.maxFileSizeMb != 0 && v.maxFileSizeMb < 512)
        return bad(QStringLiteral("File splitting must be 0 or at least 512 MB."));
    if (v.colorFormat == QStringLiteral("p010le") || v.colorFormat == QStringLiteral("yuv420p10le")) {
        if (v.codec != Codec::HEVC)
            return bad(QStringLiteral("10-bit colour needs HEVC. Change the codec to HEVC."));
        if (!v.tenBit && v.colorFormat == QStringLiteral("p010le"))
            return bad(QStringLiteral("p010le needs ten_bit=true."));
    }
    static const QStringList scales{"nearest", "bilinear", "bicubic", "lanczos"};
    if (!scales.contains(v.scaling))
        return bad(QStringLiteral("scaling must be nearest, bilinear, bicubic or lanczos."));
    if (v.mode == BitrateMode::Cbr || v.mode == BitrateMode::Vbr
        || v.mode == BitrateMode::Manual) {
        if (v.bitrateKbps < 500)
            return bad(QStringLiteral("This rate control mode needs a target bitrate of at least 500 kbit/s."));
        if (v.mode == BitrateMode::Vbr && v.maxBitrateKbps > 0
            && v.maxBitrateKbps < v.bitrateKbps)
            return bad(QStringLiteral("Maximum bitrate must not be smaller than the target."));
    }
    if (v.customOptions.size() > 300)
        return bad(QStringLiteral("Custom encoder options are too long."));
    return true;
}

bool Control::applyVideoPatch(VideoSettings &v, const QJsonObject &p, QString *error) const
{
    VideoSettings n = v;
    static const QStringList keys{
        QStringLiteral("width"), QStringLiteral("height"), QStringLiteral("fps"),
        QStringLiteral("codec"), QStringLiteral("ten_bit"), QStringLiteral("color_format"), QStringLiteral("range"),
        QStringLiteral("cursor"), QStringLiteral("bitrate_mode"), QStringLiteral("quality"),
        QStringLiteral("bitrate_kbps"), QStringLiteral("min_bitrate_kbps"),
        QStringLiteral("max_bitrate_kbps"), QStringLiteral("encoder"),
        QStringLiteral("keyframe_seconds"), QStringLiteral("max_file_size_mb"),
        QStringLiteral("scaling"), QStringLiteral("encoder_preset"),
        QStringLiteral("custom_options"), QStringLiteral("crop_left"),
        QStringLiteral("crop_top"), QStringLiteral("crop_right"), QStringLiteral("crop_bottom"),
        QStringLiteral("aspect_ratio"), QStringLiteral("crop")};
    for (auto it = p.begin(); it != p.end(); ++it) {
        if (!keys.contains(it.key())) {
            if (error)
                *error = QStringLiteral("Unknown video setting: %1").arg(it.key());
            return false;
        }
    }
    if (p.contains(QStringLiteral("width"))) n.width = p.value(QStringLiteral("width")).toInt(n.width);
    if (p.contains(QStringLiteral("height"))) n.height = p.value(QStringLiteral("height")).toInt(n.height);
    if (p.contains(QStringLiteral("fps"))) n.fps = p.value(QStringLiteral("fps")).toInt(n.fps);
    if (p.contains(QStringLiteral("codec"))) {
        const QString c = p.value(QStringLiteral("codec")).toString().toLower();
        if (c == QLatin1String("h264") || c == QLatin1String("avc"))
            n.codec = Codec::H264;
        else if (c == QLatin1String("hevc") || c == QLatin1String("h265"))
            n.codec = Codec::HEVC;
        else {
            if (error) *error = QStringLiteral("codec must be h264 or hevc.");
            return false;
        }
    }
    static const QStringList videoKeys{
        QStringLiteral("width"), QStringLiteral("height"), QStringLiteral("fps"),
        QStringLiteral("codec"), QStringLiteral("ten_bit"), QStringLiteral("color_format"),
        QStringLiteral("range"), QStringLiteral("cursor"), QStringLiteral("bitrate_mode"),
        QStringLiteral("quality"), QStringLiteral("bitrate_kbps"),
        QStringLiteral("min_bitrate_kbps"), QStringLiteral("max_bitrate_kbps"),
        QStringLiteral("encoder"), QStringLiteral("keyframe_seconds"),
        QStringLiteral("max_file_size_mb"), QStringLiteral("scaling"),
        QStringLiteral("encoder_preset"), QStringLiteral("custom_options"),
        QStringLiteral("crop_left"), QStringLiteral("crop_top"), QStringLiteral("crop_right"),
        QStringLiteral("crop_bottom"), QStringLiteral("aspect_ratio"), QStringLiteral("crop")};
    bool hasVideo = false;
    for (auto it = p.begin(); it != p.end(); ++it) {
        if (videoKeys.contains(it.key())) {
            hasVideo = true;
            break;
        }
    }
    if (!hasVideo)
        return true;
    if (p.contains(QStringLiteral("ten_bit"))) n.tenBit = p.value(QStringLiteral("ten_bit")).toBool();
    if (p.contains(QStringLiteral("color_format"))) {
        const QString f = p.value(QStringLiteral("color_format")).toString().toLower();
        if (f == QLatin1String("p010le") || f == QLatin1String("p010")
            || f == QLatin1String("yuv420p10le")) {
            n.tenBit = true;
            n.colorFormat = f == QLatin1String("yuv420p10le") ? f : QStringLiteral("p010le");
        } else if (f == QLatin1String("yuv420p") || f == QLatin1String("nv12")) {
            n.tenBit = false;
            n.colorFormat = QStringLiteral("yuv420p");
        } else if (f == QLatin1String("auto")) {
            n.colorFormat.clear();
        } else {
            if (error) *error = QStringLiteral("color_format must be auto, yuv420p or p010le.");
            return false;
        }
    }
    if (p.contains(QStringLiteral("scaling"))) {
        const QString s = p.value(QStringLiteral("scaling")).toString().toLower();
        if (s != QLatin1String("nearest") && s != QLatin1String("bilinear")
            && s != QLatin1String("bicubic") && s != QLatin1String("lanczos")) {
            if (error) *error = QStringLiteral("scaling must be nearest, bilinear, bicubic or lanczos.");
            return false;
        }
        n.scaling = s;
    }
    if (p.contains(QStringLiteral("encoder_preset"))) {
        QString preset = p.value(QStringLiteral("encoder_preset")).toString().toLower();
        if (preset == QLatin1String("auto"))
            preset.clear();
        static const QStringList allowed{"p1", "p2", "p3", "p4", "p5", "p6", "p7",
                                         "ultrafast", "superfast", "veryfast", "faster",
                                         "fast", "medium", "slow", "slower", "veryslow"};
        if (!preset.isEmpty() && !allowed.contains(preset)) {
            if (error) *error = QStringLiteral("Unknown encoder preset: %1").arg(preset);
            return false;
        }
        n.encoderPreset = preset;
    }
    if (p.contains(QStringLiteral("custom_options")))
        n.customOptions = p.value(QStringLiteral("custom_options")).toString();
    if (p.contains(QStringLiteral("crop"))) {
        if (!p.value(QStringLiteral("crop")).isObject()) {
            if (error) *error = QStringLiteral("crop must be an object with left, top, right, bottom and aspect_ratio.");
            return false;
        }
        const QJsonObject crop = p.value(QStringLiteral("crop")).toObject();
        for (auto it = crop.begin(); it != crop.end(); ++it) {
            if (it.key() != QStringLiteral("left") && it.key() != QStringLiteral("top")
                && it.key() != QStringLiteral("right") && it.key() != QStringLiteral("bottom")
                && it.key() != QStringLiteral("aspect_ratio")) {
                if (error) *error = QStringLiteral("Unknown crop setting: %1").arg(it.key());
                return false;
            }
        }
        if (crop.contains(QStringLiteral("left"))) n.cropLeft = crop.value(QStringLiteral("left")).toInt(n.cropLeft);
        if (crop.contains(QStringLiteral("top"))) n.cropTop = crop.value(QStringLiteral("top")).toInt(n.cropTop);
        if (crop.contains(QStringLiteral("right"))) n.cropRight = crop.value(QStringLiteral("right")).toInt(n.cropRight);
        if (crop.contains(QStringLiteral("bottom"))) n.cropBottom = crop.value(QStringLiteral("bottom")).toInt(n.cropBottom);
        if (crop.contains(QStringLiteral("aspect_ratio")))
            n.aspectRatio = crop.value(QStringLiteral("aspect_ratio")).toString(n.aspectRatio).trimmed().toLower();
    }
    if (p.contains(QStringLiteral("crop_left"))) n.cropLeft = p.value(QStringLiteral("crop_left")).toInt(n.cropLeft);
    if (p.contains(QStringLiteral("crop_top"))) n.cropTop = p.value(QStringLiteral("crop_top")).toInt(n.cropTop);
    if (p.contains(QStringLiteral("crop_right"))) n.cropRight = p.value(QStringLiteral("crop_right")).toInt(n.cropRight);
    if (p.contains(QStringLiteral("crop_bottom"))) n.cropBottom = p.value(QStringLiteral("crop_bottom")).toInt(n.cropBottom);
    if (p.contains(QStringLiteral("aspect_ratio")))
        n.aspectRatio = p.value(QStringLiteral("aspect_ratio")).toString(n.aspectRatio).trimmed().toLower();
    if (p.contains(QStringLiteral("range"))) {
        const QString r = p.value(QStringLiteral("range")).toString().toLower();
        if (r != QLatin1String("full") && r != QLatin1String("limited")) {
            if (error) *error = QStringLiteral("range must be full or limited.");
            return false;
        }
        n.range = r == QLatin1String("full") ? ColorRange::Full : ColorRange::Limited;
    }
    if (p.contains(QStringLiteral("cursor"))) n.recordCursor = p.value(QStringLiteral("cursor")).toBool();
    if (p.contains(QStringLiteral("bitrate_mode"))) {
        const QString m = p.value(QStringLiteral("bitrate_mode")).toString().toLower();
        if (m == QLatin1String("quality")) n.mode = BitrateMode::Quality;
        else if (m == QLatin1String("auto")) n.mode = BitrateMode::Auto;
        else if (m == QLatin1String("manual")) n.mode = BitrateMode::Manual;
        else if (m == QLatin1String("cbr")) n.mode = BitrateMode::Cbr;
        else if (m == QLatin1String("vbr")) n.mode = BitrateMode::Vbr;
        else {
            if (error) *error = QStringLiteral("bitrate_mode must be quality, auto, cbr or vbr.");
            return false;
        }
    }
    if (p.contains(QStringLiteral("quality"))) {
        const QString q = p.value(QStringLiteral("quality")).toString().toLower();
        if (q == QLatin1String("small")) n.quality = QualityPreset::SmallFiles;
        else if (q == QLatin1String("balanced")) n.quality = QualityPreset::Balanced;
        else if (q == QLatin1String("high")) n.quality = QualityPreset::HighQuality;
        else if (q == QLatin1String("maximum") || q == QLatin1String("max")) n.quality = QualityPreset::Maximum;
        else {
            if (error) *error = QStringLiteral("quality must be small, balanced, high or maximum.");
            return false;
        }
    }
    if (p.contains(QStringLiteral("bitrate_kbps")))
        n.bitrateKbps = p.value(QStringLiteral("bitrate_kbps")).toInt(n.bitrateKbps);
    if (p.contains(QStringLiteral("min_bitrate_kbps")))
        n.minBitrateKbps = p.value(QStringLiteral("min_bitrate_kbps")).toInt(n.minBitrateKbps);
    if (p.contains(QStringLiteral("max_bitrate_kbps")))
        n.maxBitrateKbps = p.value(QStringLiteral("max_bitrate_kbps")).toInt(n.maxBitrateKbps);
    if (p.contains(QStringLiteral("encoder"))) {
        const QString e = p.value(QStringLiteral("encoder")).toString().toLower();
        if (e == QLatin1String("auto")) n.encoder = EncoderPreference::Auto;
        else if (e == QLatin1String("hardware")) n.encoder = EncoderPreference::Hardware;
        else if (e == QLatin1String("software")) n.encoder = EncoderPreference::Software;
        else {
            if (error) *error = QStringLiteral("encoder must be auto, hardware or software.");
            return false;
        }
    }
    if (p.contains(QStringLiteral("keyframe_seconds")))
        n.keyframeSeconds = p.value(QStringLiteral("keyframe_seconds")).toInt(n.keyframeSeconds);
    if (p.contains(QStringLiteral("max_file_size_mb")))
        n.maxFileSizeMb = p.value(QStringLiteral("max_file_size_mb")).toInt(n.maxFileSizeMb);
    if (!validateVideo(n, error))
        return false;
    v = n;
    return true;
}

// ------------------------------------------------------------- profiles/scenes

void Control::loadStore()
{
    QFile f(m_storePath);
    if (!f.open(QIODevice::ReadOnly))
        return;
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &err);
    if (err.error == QJsonParseError::NoError && doc.isObject())
        m_store = doc.object();
}

void Control::ensureStoreShape()
{
    if (!m_store.contains(QStringLiteral("version")))
        m_store.insert(QStringLiteral("version"), 1);
    if (!m_store.value(QStringLiteral("profiles")).isArray())
        m_store.insert(QStringLiteral("profiles"), QJsonArray());
    // Credentials never belong in profiles. Strip any key that older files hold.
    QJsonArray profiles = m_store.value(QStringLiteral("profiles")).toArray();
    for (int i = 0; i < profiles.size(); ++i) {
        QJsonObject entry = profiles.at(i).toObject();
        QJsonObject stored = entry.value(QStringLiteral("settings")).toObject();
        if (stored.contains(QStringLiteral("stream"))) {
            QJsonObject stream = stored.value(QStringLiteral("stream")).toObject();
            stream.remove(QStringLiteral("stream_key"));
            QJsonArray dests = stream.value(QStringLiteral("destinations")).toArray();
            for (int j = 0; j < dests.size(); ++j) {
                QJsonObject d = dests.at(j).toObject();
                d.remove(QStringLiteral("stream_key"));
                dests.replace(j, d);
            }
            stream.insert(QStringLiteral("destinations"), dests);
            stored.insert(QStringLiteral("stream"), stream);
            entry.insert(QStringLiteral("settings"), stored);
            profiles.replace(i, entry);
        }
    }
    m_store.insert(QStringLiteral("profiles"), profiles);
    if (!m_store.value(QStringLiteral("scenes")).isArray()
        || m_store.value(QStringLiteral("scenes")).toArray().isEmpty()) {
        QJsonArray scenes;
        scenes.append(QJsonObject{{QStringLiteral("name"), QStringLiteral("Entire desktop")},
                                  {QStringLiteral("kind"), 0},
                                  {QStringLiteral("label"), QStringLiteral("Entire desktop")},
                                  {QStringLiteral("enabled"), true}});
        m_store.insert(QStringLiteral("scenes"), scenes);
        m_store.insert(QStringLiteral("active_scene"), QStringLiteral("Entire desktop"));
    }
}

bool Control::saveStore(QString *error)
{
    QDir().mkpath(QFileInfo(m_storePath).absolutePath());
    QSaveFile f(m_storePath);
    if (!f.open(QIODevice::WriteOnly)) {
        if (error) *error = QStringLiteral("Cannot write %1").arg(m_storePath);
        return false;
    }
    f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    f.write(QJsonDocument(m_store).toJson(QJsonDocument::Indented));
    if (!f.commit()) {
        if (error) *error = QStringLiteral("Cannot save %1").arg(m_storePath);
        return false;
    }
    return true;
}

QJsonArray Control::userProfiles() const
{
    return m_store.value(QStringLiteral("profiles")).toArray();
}

QJsonObject Control::userProfile(const QString &name) const
{
    for (const QJsonValue &v : userProfiles()) {
        const QJsonObject o = v.toObject();
        if (o.value(QStringLiteral("name")).toString().compare(name, Qt::CaseInsensitive) == 0)
            return o;
    }
    return {};
}

QJsonArray Control::builtinProfiles() const
{
    auto e = [](const char *name, const char *desc) {
        return QJsonObject{{QStringLiteral("name"), QString::fromLatin1(name)},
                           {QStringLiteral("description"), QString::fromLatin1(desc)},
                           {QStringLiteral("builtin"), true}};
    };
    QJsonArray a;
    a.append(e("4K Recording", "3840x2160 at 60 FPS, HEVC, high quality."));
    a.append(e("1080p Recording", "1920x1080 at 60 FPS, H.264, balanced quality."));
    a.append(e("Small File Recording", "1080p at 30 FPS with small-file quality."));
    a.append(e("High Quality Recording", "1440p at 60 FPS, HEVC, high quality."));
    a.append(e("VR Recording", "VR mirror profile at 1440p 90 FPS."));
    a.append(e("YouTube Streaming", "YouTube RTMP, 1080p60 H.264, 6000 kbps."));
    a.append(e("Twitch Streaming", "Twitch RTMP, 1080p60 H.264, 6000 kbps."));
    return a;
}

AppSettings Control::builtinSettings(const QString &name, const AppSettings &base) const
{
    AppSettings s = base;
    const QVariantMap caps = m_app->caps();
    const bool hevc = caps.value(QStringLiteral("hevc")).toBool()
                      || caps.value(QStringLiteral("x265")).toBool();
    const bool tenbit = caps.value(QStringLiteral("tenbit")).toBool();
    auto video = [&](int w, int h, int fps, Codec codec, BitrateMode mode, QualityPreset q,
                     int kbps) {
        VideoSettings v = base.recordingVideo;
        v.width = w;
        v.height = h;
        v.fps = fps;
        v.codec = codec;
        v.tenBit = codec == Codec::HEVC && tenbit && q == QualityPreset::HighQuality;
        v.mode = mode;
        v.quality = q;
        v.bitrateKbps = kbps;
        return v;
    };
    if (name.compare(QStringLiteral("4K Recording"), Qt::CaseInsensitive) == 0) {
        s.recordingVideo = video(3840, 2160, 60, hevc ? Codec::HEVC : Codec::H264,
                                 BitrateMode::Quality, QualityPreset::HighQuality, 40000);
    } else if (name.compare(QStringLiteral("1080p Recording"), Qt::CaseInsensitive) == 0) {
        s.recordingVideo = VideoSettings{};
        s.recordingVideo.mode = BitrateMode::Quality;
        s.recordingVideo.quality = QualityPreset::Balanced;
    } else if (name.compare(QStringLiteral("Small File Recording"), Qt::CaseInsensitive) == 0) {
        VideoSettings v;
        v.width = 1920;
        v.height = 1080;
        v.fps = 30;
        v.codec = Codec::H264;
        v.mode = BitrateMode::Auto;
        v.quality = QualityPreset::SmallFiles;
        v.bitrateKbps = 4000;
        s.recordingVideo = v;
    } else if (name.compare(QStringLiteral("High Quality Recording"), Qt::CaseInsensitive) == 0) {
        s.recordingVideo = video(2560, 1440, 60, hevc ? Codec::HEVC : Codec::H264,
                                 BitrateMode::Quality, QualityPreset::HighQuality, 20000);
    } else if (name.compare(QStringLiteral("VR Recording"), Qt::CaseInsensitive) == 0) {
        s.vr.enabled = true;
        s.vr.autoSwitch = true;
        s.vr.profileName = QStringLiteral("VR 1440p90");
        s.vr.video = video(2560, 1440, 90, hevc ? Codec::HEVC : Codec::H264,
                           BitrateMode::Quality, QualityPreset::HighQuality, 25000);
        s.vr.recordMirrorWhileStreaming = true;
    } else if (name.compare(QStringLiteral("YouTube Streaming"), Qt::CaseInsensitive) == 0
               || name.compare(QStringLiteral("Twitch Streaming"), Qt::CaseInsensitive) == 0) {
        const StreamProvider wantedProvider = name.startsWith(QStringLiteral("YouTube"))
                                                  ? StreamProvider::YouTube : StreamProvider::Twitch;
        for (const StreamDestination &d : s.stream.destinations) {
            if (d.provider == wantedProvider) {
                s.stream.activeDestinationId = d.id;
                syncStreamFromActive(s.stream);
                break;
            }
        }
        s.stream.provider = wantedProvider;
        VideoSettings v;
        v.width = 1920;
        v.height = 1080;
        v.fps = 60;
        v.codec = Codec::H264;
        v.mode = BitrateMode::Cbr;
        v.quality = QualityPreset::Balanced;
        v.bitrateKbps = 6000;
        v.maxBitrateKbps = 6000;
        s.streamingVideo = v;
    }
    return s;
}

QJsonObject Control::profileEntry(const QString &name, bool builtin,
                                  const QString &description) const
{
    QJsonObject o;
    o.insert(QStringLiteral("name"), name);
    o.insert(QStringLiteral("builtin"), builtin);
    o.insert(QStringLiteral("description"), description);
    if (builtin)
        o.insert(QStringLiteral("settings"),
                 redactSettings(builtinSettings(name, m_app->appSettings()).toJson()));
    else {
        const QJsonObject p = userProfile(name);
        o.insert(QStringLiteral("description"), p.value(QStringLiteral("description")).toString());
        o.insert(QStringLiteral("settings"), redactSettings(p.value(QStringLiteral("settings")).toObject()));
    }
    o.insert(QStringLiteral("active"),
             m_store.value(QStringLiteral("active_profile")).toString().compare(
                 name, Qt::CaseInsensitive) == 0);
    return o;
}

bool Control::activateProfile(const QString &name, QString *error)
{
    if (m_app->isRecording() || m_app->isStreaming()) {
        if (error)
            *error = QStringLiteral("Stop recording and streaming before switching profiles.");
        return false;
    }
    AppSettings target;
    const QJsonObject user = userProfile(name);
    if (!user.isEmpty()) {
        target = AppSettings::fromJson(user.value(QStringLiteral("settings")).toObject());
        if (!target.isValid()) {
            if (error) *error = QStringLiteral("The stored profile is not valid.");
            return false;
        }
        const StreamSettings &current = m_app->appSettings().stream;
        for (StreamDestination &d : target.stream.destinations) {
            if (!d.streamKey.isEmpty())
                continue;
            if (const StreamDestination *old = findStreamDestination(current, d.id)) {
                if (!old->streamKey.isEmpty())
                    d.streamKey = old->streamKey;
            }
        }
        syncStreamFromActive(target.stream);
    } else {
        bool found = false;
        for (const QJsonValue &v : builtinProfiles()) {
            if (v.toObject().value(QStringLiteral("name")).toString().compare(
                    name, Qt::CaseInsensitive) == 0) {
                found = true;
                break;
            }
        }
        if (!found) {
            if (error) *error = QStringLiteral("Profile not found: %1").arg(name);
            return false;
        }
        target = builtinSettings(name, m_app->appSettings());
    }
    const AppSettings current = m_app->appSettings();
    if (!target.recordingsDir.isEmpty()
        && QDir::cleanPath(target.recordingsDir) != QDir::cleanPath(current.recordingsDir)) {
        const ApprovalResult approval = requireSensitiveApproval(
            QStringLiteral("change_recording_directory"),
            QJsonObject{{QStringLiteral("directory"), target.recordingsDir}});
        if (!approval.ok) {
            if (error) *error = approval.message;
            return false;
        }
    }
    const QString targetUrl = StreamSupport::serverUrlFor(target.stream);
    const QString currentUrl = StreamSupport::serverUrlFor(current.stream);
    const bool endpointChanged = target.stream.activeDestinationId != current.stream.activeDestinationId
                                || targetUrl != currentUrl;
    if (endpointChanged && !target.stream.streamKey.isEmpty()) {
        const bool local = isLoopbackRtmpUrl(targetUrl);
        const ApprovalResult approval = requireSensitiveApproval(
            QStringLiteral("change_stream_credentials"),
            QJsonObject{{QStringLiteral("path"), name},
                        {QStringLiteral("server_url"), StreamSupport::redactServerUrl(targetUrl)},
                        {QStringLiteral("local_test"), local}});
        if (!approval.ok) {
            if (error) *error = approval.message;
            return false;
        }
    }
    m_app->applySettings(target);
    m_store.insert(QStringLiteral("active_profile"), name);
    saveStore(nullptr);
    emit changed();
    return true;
}

QJsonArray Control::scenes() const
{
    return m_store.value(QStringLiteral("scenes")).toArray();
}

QJsonObject Control::scene(const QString &name) const
{
    for (const QJsonValue &v : scenes()) {
        const QJsonObject o = v.toObject();
        if (o.value(QStringLiteral("name")).toString().compare(name, Qt::CaseInsensitive) == 0)
            return o;
    }
    return {};
}

bool Control::putScene(const QJsonObject &sceneIn, const QString &oldName, QString *error)
{
    QJsonObject s = sceneIn;
    const QString name = s.value(QStringLiteral("name")).toString().trimmed();
    if (name.isEmpty()) {
        if (error) *error = QStringLiteral("A scene name is required.");
        return false;
    }
    CaptureKind kind = CaptureKind::Desktop;
    if (s.contains(QStringLiteral("kind"))) {
        if (!kindFromName(s.value(QStringLiteral("kind")).toString(), &kind)) {
            if (error) *error = QStringLiteral("kind must be desktop, window, pipewire, vr or test.");
            return false;
        }
    } else if (const QJsonObject existing = scene(oldName); !existing.isEmpty()) {
        kind = CaptureKind(existing.value(QStringLiteral("kind")).toInt());
    }
    s.insert(QStringLiteral("name"), name);
    s.insert(QStringLiteral("kind"), int(kind));
    if (!s.contains(QStringLiteral("label")) || s.value(QStringLiteral("label")).toString().isEmpty())
        s.insert(QStringLiteral("label"), kindName(kind));
    s.insert(QStringLiteral("enabled"), s.value(QStringLiteral("enabled")).toBool(true));
    QJsonArray all = scenes();
    int found = -1;
    for (int i = 0; i < all.size(); ++i) {
        const QString n = all.at(i).toObject().value(QStringLiteral("name")).toString();
        if (n.compare(name, Qt::CaseInsensitive) == 0
            || (!oldName.isEmpty() && n.compare(oldName, Qt::CaseInsensitive) == 0)) {
            found = i;
            break;
        }
    }
    if (found >= 0)
        all.replace(found, s);
    else
        all.append(s);
    m_store.insert(QStringLiteral("scenes"), all);
    if (m_store.value(QStringLiteral("active_scene")).toString().compare(oldName,
                                                                       Qt::CaseInsensitive) == 0
        || m_store.value(QStringLiteral("active_scene")).toString().isEmpty())
        m_store.insert(QStringLiteral("active_scene"), name);
    if (!saveStore(error))
        return false;
    emit changed();
    return true;
}

bool Control::removeScene(const QString &name, QString *error)
{
    QJsonArray all = scenes();
    if (all.size() <= 1) {
        if (error) *error = QStringLiteral("The last scene cannot be removed.");
        return false;
    }
    const QString active = m_store.value(QStringLiteral("active_scene")).toString();
    if (active.compare(name, Qt::CaseInsensitive) == 0) {
        if (error) *error = QStringLiteral("Activate another scene first.");
        return false;
    }
    bool found = false;
    for (int i = 0; i < all.size(); ++i) {
        if (all.at(i).toObject().value(QStringLiteral("name")).toString().compare(
                name, Qt::CaseInsensitive) == 0) {
            all.removeAt(i);
            found = true;
            break;
        }
    }
    if (!found) {
        if (error) *error = QStringLiteral("Scene not found: %1").arg(name);
        return false;
    }
    m_store.insert(QStringLiteral("scenes"), all);
    if (!saveStore(error))
        return false;
    emit changed();
    return true;
}

bool Control::activateScene(const QString &name, QString *error)
{
    const QJsonObject s = scene(name);
    if (s.isEmpty()) {
        if (error) *error = QStringLiteral("Scene not found: %1").arg(name);
        return false;
    }
    if (!s.value(QStringLiteral("enabled")).toBool(true)) {
        if (error) *error = QStringLiteral("That scene is disabled.");
        return false;
    }
    SourceSettings src;
    src.kind = CaptureKind(std::clamp(s.value(QStringLiteral("kind")).toInt(), 0, 4));
    src.label = s.value(QStringLiteral("label")).toString();
    src.pipewireNode = s.value(QStringLiteral("node")).toString();
    src.restoreToken = s.value(QStringLiteral("token")).toString();
    if (src.kind == CaptureKind::VrMirror) {
        AppSettings settings = m_app->appSettings();
        settings.vr.mirror = src;
        settings.vr.enabled = true;
        m_app->applySettings(settings);
    } else if (!m_app->setSourceSettings(src, error)) {
        return false;
    }
    m_store.insert(QStringLiteral("active_scene"), s.value(QStringLiteral("name")).toString());
    saveStore(nullptr);
    emit changed();
    return true;
}

QString Control::kindName(CaptureKind k) const
{
    switch (k) {
    case CaptureKind::Desktop: return QStringLiteral("desktop");
    case CaptureKind::Window: return QStringLiteral("window");
    case CaptureKind::PipeWireNode: return QStringLiteral("pipewire");
    case CaptureKind::VrMirror: return QStringLiteral("vr");
    case CaptureKind::TestPattern: return QStringLiteral("test");
    }
    return QStringLiteral("desktop");
}

bool Control::kindFromName(const QString &name, CaptureKind *kind) const
{
    const QString n = name.toLower();
    if (n == QLatin1String("desktop") || n == QLatin1String("screen") || n == QLatin1String("monitor"))
        *kind = CaptureKind::Desktop;
    else if (n == QLatin1String("window"))
        *kind = CaptureKind::Window;
    else if (n == QLatin1String("pipewire") || n == QLatin1String("node"))
        *kind = CaptureKind::PipeWireNode;
    else if (n == QLatin1String("vr") || n == QLatin1String("mirror"))
        *kind = CaptureKind::VrMirror;
    else if (n == QLatin1String("test") || n == QLatin1String("pattern"))
        *kind = CaptureKind::TestPattern;
    else
        return false;
    return true;
}

// -------------------------------------------------------------- recordings

QString Control::resolveRecordingPath(const QString &value, QString *error) const
{
    const QString root = QFileInfo(m_app->recordingsDir()).canonicalFilePath();
    if (root.isEmpty()) {
        if (error) *error = QStringLiteral("The recordings folder is not available.");
        return {};
    }
    const QString input = value.trimmed();
    if (input.isEmpty() || input.contains(QChar(0))) {
        if (error) *error = QStringLiteral("A recording path or name is required.");
        return {};
    }
    QFileInfo info(input);
    QString name;
    if (info.isAbsolute()) {
        if (!isContainedRecordingFile(root, input, &name, error))
            return {};
    } else {
        if (input.contains(QLatin1Char('/')) || input.contains(QLatin1Char('\\'))
            || input == QLatin1String(".") || input == QLatin1String("..")
            || input.contains(QStringLiteral(".."))) {
            if (error)
                *error = QStringLiteral("Recording paths must be a file name directly inside the recordings folder, without traversal.");
            return {};
        }
        const QString candidate = root + QLatin1Char('/') + input;
        if (!isContainedRecordingFile(root, candidate, &name, error))
            return {};
    }
    const QString canonical = root + QLatin1Char('/') + name;
    if (!isContainedRecordingFile(root, canonical, &name, error))
        return {};
    return canonical;
}

// ------------------------------------------------------- settings validation

bool Control::resolveMic(const QString &value, QString *node, QString *label, QString *error) const
{
    if (value.isEmpty()) {
        node->clear();
        label->clear();
        return true;
    }
    const QVariantList labels = m_app->micDeviceLabels();
    const QVariantList values = m_app->micDeviceValues();
    for (int i = 0; i < values.size(); ++i) {
        if (values.at(i).toString() == value
            || labels.at(i).toString().compare(value, Qt::CaseInsensitive) == 0) {
            *node = values.at(i).toString();
            *label = labels.at(i).toString();
            return true;
        }
    }
    if (error) *error = QStringLiteral("Microphone not found: %1").arg(value);
    return false;
}

bool Control::resolveSink(const QString &value, QString *node, QString *label, QString *error) const
{
    if (value.isEmpty()) {
        node->clear();
        label->clear();
        return true;
    }
    const QVariantList labels = m_app->sinkDeviceLabels();
    const QVariantList values = m_app->sinkDeviceValues();
    for (int i = 0; i < values.size(); ++i) {
        if (values.at(i).toString() == value
            || labels.at(i).toString().compare(value, Qt::CaseInsensitive) == 0) {
            *node = values.at(i).toString();
            *label = labels.at(i).toString();
            return true;
        }
    }
    if (error) *error = QStringLiteral("Audio output not found: %1").arg(value);
    return false;
}

bool Control::resolveApp(const QString &app, const QString &node, QVector<int> *rows,
                         QString *error) const
{
    AudioAppModel *m = m_app->audioApps();
    m->refresh();
    rows->clear();
    for (int i = 0; i < m->count(); ++i) {
        const QModelIndex idx = m->index(i, 0);
        const QString name = m->data(idx, AudioAppModel::AppNameRole).toString();
        const QString display = m->data(idx, AudioAppModel::DisplayRole).toString();
        const QString appId = m->data(idx, AudioAppModel::AppIdRole).toString();
        const QString n = m->data(idx, AudioAppModel::NodeRole).toString();
        const bool matches = name.compare(app, Qt::CaseInsensitive) == 0
                             || display.compare(app, Qt::CaseInsensitive) == 0
                             || (!appId.isEmpty() && appId.compare(app, Qt::CaseInsensitive) == 0)
                             || n.compare(app, Qt::CaseInsensitive) == 0;
        if (!matches)
            continue;
        if (!node.isEmpty() && n != node)
            continue;
        rows->append(i);
    }
    if (rows->isEmpty()) {
        if (error) *error = QStringLiteral("No running or saved audio application matches '%1'%2.")
                                .arg(app, node.isEmpty() ? QString() : QStringLiteral(" and node ") + node);
        return false;
    }
    return true;
}

// ---------------------------------------------------------------- resources

QList<Control::Resource> Control::resources() const
{
    auto r = [](const char *uri, const char *name, const char *desc) {
        return Resource{QString::fromLatin1(uri), QString::fromLatin1(name),
                        QString::fromLatin1(desc), QStringLiteral("application/json")};
    };
    return {
        r("recorder://status", "Recorder status", "Recording, streaming and capture state."),
        r("recorder://capabilities", "Hardware capabilities", "GPU, encoders and portal."),
        r("recorder://settings", "Recorder settings", "All settings with secrets removed."),
        r("recording://status", "Recording status", "Timer, size, bitrate, encoder."),
        r("recording://recent", "Recent recordings", "Latest files in the recordings folder."),
        r("recording://library", "Recordings library", "Every recording with file metadata."),
        r("recording://storage", "Recording storage", "Folder, free space and filename rules."),
        r("output://status", "Output status", "Separate recording and streaming state, duration, bitrate, errors and shared capture."),
        r("output://recording", "Output recording", "Independent recording status and recording-only settings."),
        r("output://streaming", "Output streaming", "Independent streaming status and streaming-only settings."),
        r("output://statistics", "Output statistics", "Separate recording and streaming counters and dropped-frame percentages."),
        r("output://resources", "Output resources", "CPU, memory, GPU, encoder utilization, disk write, upload and feasibility warnings."),
        r("output://errors", "Output errors", "Separate recording and streaming error histories with credentials redacted."),
        r("streaming://status", "Streaming status", "Live state, destination, duration, bitrate, network health, reconnection and errors."),
        r("streaming://settings", "Streaming settings", "Destinations, reconnect and bitrate options, video and audio settings."),
        r("streaming://destinations", "Streaming destinations", "Saved YouTube, Twitch and custom destinations with keys removed."),
        r("streaming://statistics", "Streaming statistics", "Session counters, bitrates, dropped-frame breakdown and encoder timing."),
        r("streaming://audio", "Streaming audio", "Independent streaming mix, application routes, quality and levels."),
        r("streaming://network", "Streaming network", "Upload rate, target, stability, backpressure and reconnection state."),
        r("streaming://errors", "Streaming errors", "Recent streaming errors with credentials redacted."),
        r("audio://devices", "Audio devices", "Microphones, audio outputs, defaults and connection state."),
        r("audio://applications", "Audio applications", "Running and saved streams with both mixes."),
        r("audio://recording-mix", "Recording audio mix", "Recording mixer, microphone processing and application routing."),
        r("audio://streaming-mix", "Streaming audio mix", "Streaming mixer, microphone processing and application routing."),
        r("audio://microphone", "Microphone settings", "Microphone selection and processing for both mixes."),
        r("audio://tracks", "Audio tracks", "Recording tracks, names, levels and source assignment."),
        r("audio://status", "Audio status", "Device, routing, application and level status."),
        r("audio://routing", "Audio routing", "Complete recording and streaming audio routing."),
        r("video://settings", "Video settings", "Recording, streaming and VR video settings."),
        r("video://capabilities", "Video capabilities", "Supported codecs, limits and presets."),
        r("video://presets", "Video presets", "Built-in and user recording presets."),
        r("vr://status", "VR status", "Runtime, headset, session, application, capture source and VR profile."),
        r("vr://runtime", "VR runtime", "Active OpenXR runtime, available runtimes, OpenVR compatibility layer and direct capture status."),
        r("vr://session", "VR session", "Headset connection, session state, running VR application and mirror window note."),
        r("vr://application", "VR application", "Active VR application, process information and running applications."),
        r("vr://sources", "VR capture sources", "Detected mirror windows, displays, unsupported direct/stereo entries and diagnostic test pattern."),
        r("vr://capture-settings", "VR capture settings", "VR video settings, source assessment, upscaling warnings, recovery and capture state."),
        r("vr://audio", "VR audio", "VR audio devices, routing flags and effective recording/streaming mixes."),
        r("vr://performance", "VR performance", "VR app FPS, capture FPS, recording FPS, streaming FPS, dropped frames, encoder lag and GPU/CPU usage."),
        r("vr://diagnostics", "VR diagnostics", "Checks, issues and capture mode status for VR and WiVRn."),
        r("wivrn://status", "WiVRn status", "WiVRn installation, D-Bus service, headset, session, refresh rates, codecs and log summary."),
        r("system://statistics", "System statistics", "CPU, memory, GPU and disk."),
        r("profiles://list", "Unified profiles", "Built-in and user unified profiles with type, category, assignments and last-used date."),
        r("profiles://active", "Active profile", "Currently active unified profile, default profile and active game."),
        r("profiles://assignments", "Game profile assignments", "Application/game profile matching rules and automatic switching state."),
        r("performance://status", "Performance status", "Live CPU, memory, GPU, encoder, capture, audio, disk, network and VR metrics."),
        r("performance://capabilities", "Hardware capabilities", "Detected GPU/CPU/memory, encoders, codecs, presets, formats, resolutions and limits."),
        r("performance://recommendations", "Performance recommendations", "Current performance recommendations from real measurements."),
        r("performance://benchmarks", "Benchmark results", "Stored benchmark reports and latest comparison."),
        r("diagnostics://status", "Diagnostics status", "Component status, application diagnostics, performance and runtime information."),
        r("diagnostics://errors", "Diagnostics errors", "Recent log warnings/errors plus recording and streaming error entries."),
        r("mcp://status", "MCP status", "Client, permissions and server state."),
        r("overlay://status", "Overlay status", "Visibility, backend, hotkeys and monitor."),
        r("overlay://displays", "Overlay displays", "Connected displays, the selected overlay display and its availability."),
    };
}

QJsonObject Control::readResource(const QString &uri) const
{
    if (uri == QStringLiteral("profiles://list")) {
        QJsonArray profiles;
        QStringList categories;
        for (const QVariant &v : m_app->unifiedProfiles()) {
            QJsonObject o = QJsonObject::fromVariantMap(v.toMap());
            o.insert(QStringLiteral("description"), o.value(QStringLiteral("note")).toString());
            const QString cat = o.value(QStringLiteral("category")).toString();
            if (!cat.isEmpty() && !categories.contains(cat)) categories << cat;
            profiles.append(o);
        }
        categories.sort();
        QJsonArray scenes;
        for (const QJsonValue &v : this->scenes()) {
            QJsonObject s = v.toObject();
            s.remove(QStringLiteral("token"));
            scenes.append(s);
        }
        return QJsonObject{
            {QStringLiteral("profiles"), profiles},
            {QStringLiteral("categories"), QJsonArray::fromStringList(categories)},
            {QStringLiteral("active_profile"), m_app->activeProfileId().isEmpty() ? QJsonValue(QJsonValue::Null)
                                                                                  : QJsonValue(m_app->activeProfileName())},
            {QStringLiteral("active_profile_id"), m_app->activeProfileId()},
            {QStringLiteral("default_profile_id"), m_app->appSettings().defaultProfileId},
            {QStringLiteral("auto_profile_switching"), m_app->autoProfileSwitching()},
            {QStringLiteral("scenes"), scenes}};
    }
    if (uri == QStringLiteral("profiles://active")) {
        const QString id = m_app->activeProfileId();
        QJsonObject o = id.isEmpty() ? QJsonObject{}
                                     : QJsonObject::fromVariantMap(m_app->unifiedProfileInfo(id));
        o.insert(QStringLiteral("active_profile"), id.isEmpty() ? QStringLiteral("Custom setup") : m_app->activeProfileName());
        o.insert(QStringLiteral("active_profile_id"), id);
        o.insert(QStringLiteral("default_profile_id"), m_app->appSettings().defaultProfileId);
        o.insert(QStringLiteral("active_game"), m_app->activeGameName());
        o.insert(QStringLiteral("auto_profile_switching"), m_app->autoProfileSwitching());
        return o;
    }
    if (uri == QStringLiteral("profiles://assignments")) {
        return QJsonObject{
            {QStringLiteral("assignments"), QJsonArray::fromVariantList(m_app->gameProfileAssignments())},
            {QStringLiteral("auto_profile_switching"), m_app->autoProfileSwitching()},
            {QStringLiteral("active_game"), m_app->activeGameName()},
            {QStringLiteral("running_applications"), QJsonArray::fromVariantList(m_app->detectedApplications())},
            {QStringLiteral("detected_games"), QJsonArray::fromVariantList(m_app->detectedGames())}};
    }
    if (uri == QStringLiteral("performance://status")) return QJsonObject::fromVariantMap(m_app->performanceStatusMap());
    if (uri == QStringLiteral("performance://capabilities")) return QJsonObject::fromVariantMap(m_app->hardwareCapabilities());
    if (uri == QStringLiteral("performance://recommendations")) {
        const QVariantList recs = m_app->performanceRecommendations();
        return QJsonObject{{QStringLiteral("recommendations"), QJsonArray::fromVariantList(recs)},
                           {QStringLiteral("count"), recs.size()},
                           {QStringLiteral("healthy"), recs.isEmpty()},
                           {QStringLiteral("timestamp"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}};
    }
    if (uri == QStringLiteral("performance://benchmarks")) {
        return QJsonObject{{QStringLiteral("results"), QJsonArray::fromVariantList(m_app->benchmarkResults())},
                           {QStringLiteral("count"), m_app->benchmarkResults().size()},
                           {QStringLiteral("comparison"), QJsonObject::fromVariantMap(m_app->benchmarkComparisonJson())},
                           {QStringLiteral("disclaimer"), QStringLiteral("Controlled test-pattern benchmarks are not guaranteed real-game performance.")}};
    }
    if (uri == QStringLiteral("diagnostics://status")) {
        return QJsonObject{
            {QStringLiteral("application"), statusJson()},
            {QStringLiteral("diagnostics"), diagnosticsJson()},
            {QStringLiteral("performance"), QJsonObject::fromVariantMap(m_app->performanceStatusMap())},
            {QStringLiteral("runtime"), QJsonObject{
                 {QStringLiteral("version"), m_app->version()},
                 {QStringLiteral("pid"), double(QCoreApplication::applicationPid())},
                 {QStringLiteral("qt_version"), QString::fromLatin1(qVersion())},
                 {QStringLiteral("platform"), QGuiApplication::platformName()},
                 {QStringLiteral("headless"), m_app->isHeadless()},
                 {QStringLiteral("recordings_dir"), m_app->recordingsDir()},
                 {QStringLiteral("config_path"), m_app->general()->configPath()}}},
            {QStringLiteral("resources"), resourceUsageJson()}};
    }
    if (uri == QStringLiteral("diagnostics://errors")) {
        QJsonObject o = errorsJson(50);
        o.insert(QStringLiteral("recording_errors"), recordingErrorsJson());
        o.insert(QStringLiteral("streaming_errors"), streamErrorsJson());
        o.insert(QStringLiteral("output_errors"), outputErrorsJson());
        o.insert(QStringLiteral("recording_error"), m_app->recordingError());
        o.insert(QStringLiteral("streaming_error"), m_app->streamError());
        return o;
    }
    if (uri == QStringLiteral("recorder://status")) return statusJson();
    if (uri == QStringLiteral("recorder://capabilities")) {
        QJsonObject o = QJsonObject::fromVariantMap(m_app->caps());
        o.insert(QStringLiteral("caps_ready"), m_app->capsReady());
        o.insert(QStringLiteral("engine"), m_app->engineSummary());
        return o;
    }
    if (uri == QStringLiteral("recorder://settings")) return settingsJson();
    if (uri == QStringLiteral("recording://status")) return recordingStatusJson();
    if (uri == QStringLiteral("output://status")) return outputStatusJson();
    if (uri == QStringLiteral("output://recording")) return outputRecordingResourceJson();
    if (uri == QStringLiteral("output://streaming")) return outputStreamingResourceJson();
    if (uri == QStringLiteral("output://statistics")) return outputStatisticsJson();
    if (uri == QStringLiteral("output://resources")) return resourceUsageJson();
    if (uri == QStringLiteral("output://errors")) return outputErrorsJson();
    if (uri == QStringLiteral("streaming://status")) return streamStatusJson();
    if (uri == QStringLiteral("streaming://settings")) return streamJson();
    if (uri == QStringLiteral("streaming://destinations")) return streamDestinationsJson();
    if (uri == QStringLiteral("streaming://statistics")) return streamStatisticsJson();
    if (uri == QStringLiteral("streaming://audio")) return streamAudioJson();
    if (uri == QStringLiteral("streaming://network")) return streamNetworkJson();
    if (uri == QStringLiteral("streaming://errors")) return streamErrorsJson();
    if (uri == QStringLiteral("recording://recent")) {
        QJsonArray files;
        m_app->recordings()->refresh(m_app->recordingsDir());
        for (int i = 0; i < m_app->recordings()->count() && i < 20; ++i)
            files.append(QJsonObject::fromVariantMap(m_app->recordings()->get(i)));
        return QJsonObject{{QStringLiteral("folder"), m_app->recordingsDir()},
                           {QStringLiteral("count"), files.size()},
                           {QStringLiteral("items"), files}};
    }
    if (uri == QStringLiteral("audio://devices")) {
        const AppSettings s = m_app->appSettings();
        auto labelFor = [](const QVariantList &list, const QString &node) {
            for (const QVariant &v : list) {
                const QVariantMap m = v.toMap();
                if (m.value(QStringLiteral("value")).toString() == node)
                    return m.value(QStringLiteral("label")).toString();
            }
            return QString();
        };
        return QJsonObject{{QStringLiteral("microphones"), QJsonArray::fromVariantList(m_app->micDevices())},
                           {QStringLiteral("outputs"), QJsonArray::fromVariantList(m_app->sinkDevices())},
                           {QStringLiteral("default_microphone"), m_app->defaultInputDevice()},
                           {QStringLiteral("default_output"), m_app->defaultOutputDevice()},
                           {QStringLiteral("default_microphone_label"), labelFor(m_app->micDevices(), m_app->defaultInputDevice())},
                           {QStringLiteral("default_output_label"), labelFor(m_app->sinkDevices(), m_app->defaultOutputDevice())},
                           {QStringLiteral("recording_microphone"), s.recordingAudio.micNode},
                           {QStringLiteral("streaming_microphone"), s.streamingAudio.micNode},
                           {QStringLiteral("recording_output"), s.recordingAudio.desktopSink},
                           {QStringLiteral("streaming_output"), s.streamingAudio.desktopSink},
                           {QStringLiteral("warning"), m_app->audioWarning()}};
    }
    if (uri == QStringLiteral("audio://applications")) {
        const AppSettings s = m_app->appSettings();
        return QJsonObject{{QStringLiteral("applications"), appsJson()},
                           {QStringLiteral("recording_mode"), appRoutingModeName(s.recordingAudio.appMode)},
                           {QStringLiteral("streaming_mode"), appRoutingModeName(s.streamingAudio.appMode)}};
    }
    if (uri == QStringLiteral("audio://recording-mix"))
        return mixJson(m_app->appSettings().recordingAudio);
    if (uri == QStringLiteral("audio://streaming-mix"))
        return mixJson(m_app->appSettings().streamingAudio);
    if (uri == QStringLiteral("audio://microphone")) {
        const AppSettings s = m_app->appSettings();
        return QJsonObject{{QStringLiteral("recording"), audioJson(s.recordingAudio, true)},
                           {QStringLiteral("streaming"), audioJson(s.streamingAudio, false)},
                           {QStringLiteral("devices"), QJsonArray::fromVariantList(m_app->micDevices())},
                           {QStringLiteral("default_input"), m_app->defaultInputDevice()}};
    }
    if (uri == QStringLiteral("audio://tracks")) {
        const AudioProfile &a = m_app->appSettings().recordingAudio;
        return QJsonObject{{QStringLiteral("tracks"), audioJson(a, true).value(QStringLiteral("tracks"))},
                           {QStringLiteral("track_count"), a.trackCount},
                           {QStringLiteral("codec"), a.audioCodec},
                           {QStringLiteral("sample_rate"), a.audioSampleRate},
                           {QStringLiteral("channels"), a.audioChannels},
                           {QStringLiteral("bitrate_kbps"), a.audioBitrateKbps},
                           {QStringLiteral("container"), m_app->appSettings().container == QStringLiteral("mp4")
                                                             ? QStringLiteral("mkv+mp4")
                                                             : QStringLiteral("mkv")}};
    }
    if (uri == QStringLiteral("audio://status")) {
        const AppSettings s = m_app->appSettings();
        QJsonArray levels;
        for (int i = 0; i < m_app->audioApps()->count(); ++i) {
            const QModelIndex idx = m_app->audioApps()->index(i, 0);
            levels.append(QJsonObject{{QStringLiteral("app"), m_app->audioApps()->data(idx, AudioAppModel::AppNameRole).toString()},
                                      {QStringLiteral("node"), m_app->audioApps()->data(idx, AudioAppModel::NodeRole).toString()},
                                      {QStringLiteral("level"), m_app->audioApps()->data(idx, AudioAppModel::LevelRole).toDouble()}});
        }
        auto busLevels = [this](bool recording) {
            QJsonArray out;
            for (const QVariant &v : m_app->audioBusLevels(recording))
                out.append(v.toDouble());
            return out;
        };
        return QJsonObject{{QStringLiteral("engine_running"), true},
                           {QStringLiteral("channel_count"), m_app->audioChannelCount()},
                           {QStringLiteral("microphones"), m_app->micDevices().size()},
                           {QStringLiteral("outputs"), m_app->sinkDevices().size()},
                           {QStringLiteral("applications"), appsJson()},
                           {QStringLiteral("recording"), audioJson(s.recordingAudio, true)},
                           {QStringLiteral("streaming"), audioJson(s.streamingAudio, false)},
                           {QStringLiteral("levels"), QJsonObject{{QStringLiteral("mic"), m_app->micLevel()},
                                                               {QStringLiteral("desktop"), m_app->desktopLevel()},
                                                               {QStringLiteral("applications"), m_app->appsLevel()},
                                                               {QStringLiteral("streaming_mic"), m_app->streamingMicLevel()},
                                                               {QStringLiteral("streaming_desktop"), m_app->streamingDesktopLevel()},
                                                               {QStringLiteral("streaming_applications"), m_app->streamingAppsLevel()},
                                                               {QStringLiteral("recording_track_levels"), busLevels(true)},
                                                               {QStringLiteral("streaming_track_levels"), busLevels(false)},
                                                               {QStringLiteral("apps"), levels}}},
                           {QStringLiteral("warning"), m_app->audioWarning()},
                           {QStringLiteral("recording_active"), m_app->isRecording()},
                           {QStringLiteral("streaming_active"), m_app->isStreaming()}};
    }
    if (uri == QStringLiteral("audio://routing"))
        return QJsonObject{{QStringLiteral("recording"), audioJson(m_app->appSettings().recordingAudio, true)},
                           {QStringLiteral("streaming"), audioJson(m_app->appSettings().streamingAudio, false)},
                           {QStringLiteral("recording_mix"), mixJson(m_app->appSettings().recordingAudio)},
                           {QStringLiteral("streaming_mix"), mixJson(m_app->appSettings().streamingAudio)}};
    if (uri == QStringLiteral("video://settings")) {
        const AppSettings s = m_app->appSettings();
        return QJsonObject{{QStringLiteral("recording"), videoJson(s.recordingVideo)},
                           {QStringLiteral("streaming"), videoJson(s.streamingVideo)},
                           {QStringLiteral("vr"), videoJson(s.vr.video)}};
    }
    if (uri == QStringLiteral("video://presets")) {
        QJsonArray presets;
        for (const VideoPreset &p : builtInVideoPresets()) {
            QJsonObject o{{QStringLiteral("id"), p.id}, {QStringLiteral("name"), p.name},
                          {QStringLiteral("builtin"), true}, {QStringLiteral("note"), p.note},
                          {QStringLiteral("video"), videoJson(p.video)}};
            presets.append(o);
        }
        for (const VideoPreset &p : m_app->appSettings().customPresets) {
            QJsonObject o{{QStringLiteral("id"), p.id}, {QStringLiteral("name"), p.name},
                          {QStringLiteral("builtin"), false}, {QStringLiteral("note"), p.note},
                          {QStringLiteral("video"), videoJson(p.video)}};
            presets.append(o);
        }
        return QJsonObject{{QStringLiteral("presets"), presets}};
    }
    if (uri == QStringLiteral("video://capabilities")) {
        QJsonObject o = QJsonObject::fromVariantMap(m_app->caps());
        o.insert(QStringLiteral("presets"), builtinProfiles());
        o.insert(QStringLiteral("video_presets"), readResource(QStringLiteral("video://presets"))
                                                        .value(QStringLiteral("presets")));
        o.insert(QStringLiteral("limits"), QJsonObject{{QStringLiteral("h264_max_width"), 4096},
                                                        {QStringLiteral("hevc_max_width"), 8192},
                                                        {QStringLiteral("max_height"), 4320},
                                                        {QStringLiteral("max_fps"), 240},
                                                        {QStringLiteral("fps_options"), QJsonArray{24, 30, 60, 90, 120}},
                                                        {QStringLiteral("scaling"), QJsonArray{"nearest", "bilinear", "bicubic", "lanczos"}},
                                                        {QStringLiteral("color_formats"), QJsonArray{"yuv420p", "p010le", "yuv420p10le"}}});
        return o;
    }
    if (uri == QStringLiteral("recording://library")) {
        QJsonArray files;
        m_app->recordings()->refresh(m_app->recordingsDir());
        for (int i = 0; i < m_app->recordings()->count(); ++i) {
            const QVariantMap row = m_app->recordings()->get(i);
            QJsonObject o = QJsonObject::fromVariantMap(row);
            const QFileInfo fi(row.value(QStringLiteral("path")).toString());
            o.insert(QStringLiteral("bytes"), double(fi.size()));
            o.insert(QStringLiteral("location"), fi.absolutePath());
            files.append(o);
        }
        return QJsonObject{{QStringLiteral("folder"), m_app->recordingsDir()},
                           {QStringLiteral("count"), files.size()},
                           {QStringLiteral("items"), files}};
    }
    if (uri == QStringLiteral("recording://storage")) {
        const AppSettings s = m_app->appSettings();
        const QStorageInfo storage(s.recordingsDir);
        return QJsonObject{{QStringLiteral("directory"), s.recordingsDir},
                           {QStringLiteral("exists"), QFileInfo(s.recordingsDir).exists()},
                           {QStringLiteral("writable"), QFileInfo(s.recordingsDir).isWritable()},
                           {QStringLiteral("filename_template"), s.filenameTemplate},
                           {QStringLiteral("date_format"), s.dateFormat},
                           {QStringLiteral("time_format"), s.timeFormat},
                           {QStringLiteral("filename_example"),
                            recordingBaseName(s, s.recordingVideo) + QStringLiteral(".mkv")},
                           {QStringLiteral("free_bytes"), double(storage.bytesAvailable())},
                           {QStringLiteral("total_bytes"), double(storage.bytesTotal())},
                           {QStringLiteral("low_space_warning_gb"), s.lowSpaceWarningGb},
                           {QStringLiteral("low_space"),
                            storage.bytesAvailable() < qint64(s.lowSpaceWarningGb) * 1024 * 1024 * 1024},
                           {QStringLiteral("auto_cleanup"), s.autoCleanup},
                           {QStringLiteral("cleanup_keep_days"), s.cleanupKeepDays},
                           {QStringLiteral("cleanup_note"),
                            QStringLiteral("A preference only. Nebula never deletes a recording without an explicit confirmed request.")}};
    }
    if (uri == QStringLiteral("vr://status")) return vrJson();
    if (uri == QStringLiteral("vr://runtime")) return QJsonObject::fromVariantMap(m_app->vrOpenXrMap());
    if (uri == QStringLiteral("vr://session")) {
        const QVariantMap s = m_app->vrStatusMap();
        QJsonObject o;
        o.insert(QStringLiteral("session"), QJsonObject::fromVariantMap(s.value(QStringLiteral("session")).toMap()));
        o.insert(QStringLiteral("headset"), QJsonObject::fromVariantMap(s.value(QStringLiteral("headset")).toMap()));
        o.insert(QStringLiteral("application"), QJsonObject::fromVariantMap(s.value(QStringLiteral("application")).toMap()));
        o.insert(QStringLiteral("session_state"), s.value(QStringLiteral("session_state")).toString());
        o.insert(QStringLiteral("headset_connected"), s.value(QStringLiteral("headset_connected")).toBool());
        o.insert(QStringLiteral("session_running"), s.value(QStringLiteral("session_running")).toBool());
        o.insert(QStringLiteral("mirror_note"), s.value(QStringLiteral("mirror_note")).toString());
        o.insert(QStringLiteral("mirror_window_present"), s.value(QStringLiteral("mirror_window_present")).toBool());
        o.insert(QStringLiteral("mirror_missing"), s.value(QStringLiteral("mirror_missing")).toBool());
        return o;
    }
    if (uri == QStringLiteral("vr://application")) {
        const QVariantMap s = m_app->vrStatusMap();
        return QJsonObject{
            {QStringLiteral("application"), QJsonObject::fromVariantMap(s.value(QStringLiteral("application")).toMap())},
            {QStringLiteral("applications"), QJsonArray::fromVariantList(s.value(QStringLiteral("applications")).toList())},
            {QStringLiteral("windows"), QJsonArray::fromVariantList(s.value(QStringLiteral("windows")).toList())},
            {QStringLiteral("mirror_note"), s.value(QStringLiteral("mirror_note")).toString()}};
    }
    if (uri == QStringLiteral("vr://sources")) {
        const QVariantMap s = m_app->vrStatusMap();
        return QJsonObject{
            {QStringLiteral("sources"), QJsonArray::fromVariantList(m_app->vrSources())},
            {QStringLiteral("selected"), QJsonObject::fromVariantMap(s.value(QStringLiteral("selected_source")).toMap())},
            {QStringLiteral("mirror_note"), s.value(QStringLiteral("mirror_note")).toString()},
            {QStringLiteral("mirror_window_present"), s.value(QStringLiteral("mirror_window_present")).toBool()},
            {QStringLiteral("window_probe_supported"), m_app->vrWindowProbeSupported()},
            {QStringLiteral("window_probe_error"), m_app->vrWindowProbeError()}};
    }
    if (uri == QStringLiteral("vr://capture-settings")) {
        QJsonObject o = QJsonObject::fromVariantMap(m_app->vrCaptureInfoMap());
        o.insert(QStringLiteral("video"), videoJson(m_app->appSettings().vr.video));
        o.insert(QStringLiteral("streaming_video"), videoJson(m_app->appSettings().streamingVideo));
        o.insert(QStringLiteral("selected_source"), sourceJson(m_app->appSettings().vr.mirror));
        return o;
    }
    if (uri == QStringLiteral("vr://audio")) return QJsonObject::fromVariantMap(m_app->vrAudioSettingsMap());
    if (uri == QStringLiteral("vr://performance")) return QJsonObject::fromVariantMap(m_app->vrPerformanceMap());
    if (uri == QStringLiteral("vr://diagnostics")) return QJsonObject::fromVariantMap(m_app->vrDiagnosticsMap());
    if (uri == QStringLiteral("wivrn://status")) return QJsonObject::fromVariantMap(m_app->vrWivrnMap());
    if (uri == QStringLiteral("system://statistics")) return systemJson();
    if (uri == QStringLiteral("overlay://status")) {
        if (m_app->hasOverlayWindow())
            return m_app->handleOverlayRpc(QStringLiteral("get_overlay_status"), {}, nullptr);
        QString error;
        QJsonObject o = overlayCall(QStringLiteral("get_overlay_status"), {}, &error);
        if (!error.isEmpty()) {
            o = m_app->handleOverlayRpc(QStringLiteral("get_overlay_status"), {}, nullptr);
            o.insert(QStringLiteral("desktop_app_running"), false);
        } else {
            o.insert(QStringLiteral("desktop_app_running"), true);
        }
        return o;
    }
    if (uri == QStringLiteral("overlay://displays")) {
        if (m_app->hasOverlayWindow())
            return m_app->handleOverlayRpc(QStringLiteral("list_displays"), {}, nullptr);
        QString error;
        QJsonObject o = overlayCall(QStringLiteral("list_displays"), {}, &error);
        if (!error.isEmpty()) {
            o = m_app->handleOverlayRpc(QStringLiteral("list_displays"), {}, nullptr);
            o.insert(QStringLiteral("desktop_app_running"), false);
        } else {
            o.insert(QStringLiteral("desktop_app_running"), true);
        }
        return o;
    }
    if (uri == QStringLiteral("profiles://list")) {
        QJsonArray profiles;
        for (const QJsonValue &v : builtinProfiles())
            profiles.append(profileEntry(v.toObject().value(QStringLiteral("name")).toString(), true, v.toObject().value(QStringLiteral("description")).toString()));
        for (const QJsonValue &v : userProfiles()) {
            const QJsonObject p = v.toObject();
            profiles.append(profileEntry(p.value(QStringLiteral("name")).toString(), false, p.value(QStringLiteral("description")).toString()));
        }
        QJsonArray sceneList;
        const QString active = m_store.value(QStringLiteral("active_scene")).toString();
        for (const QJsonValue &v : scenes()) {
            QJsonObject s = v.toObject();
            s.insert(QStringLiteral("active"),
                     s.value(QStringLiteral("name")).toString().compare(active, Qt::CaseInsensitive) == 0);
            s.remove(QStringLiteral("token"));
            sceneList.append(s);
        }
        return QJsonObject{{QStringLiteral("profiles"), profiles},
                           {QStringLiteral("active_profile"), m_store.value(QStringLiteral("active_profile"))},
                           {QStringLiteral("scenes"), sceneList},
                           {QStringLiteral("active_scene"), active}};
    }
    if (uri == QStringLiteral("mcp://status"))
        return QJsonObject{{QStringLiteral("permissions"), permissionName(m_permission)},
                           {QStringLiteral("trusted"), m_trusted},
                           {QStringLiteral("client"), m_clientName},
                           {QStringLiteral("client_version"), m_clientVersion},
                           {QStringLiteral("tools"), tools().size()},
                           {QStringLiteral("resources"), resources().size() + 2}};
    return {};
}

// ------------------------------------------------------------------ prompts

QList<Control::Prompt> Control::prompts() const
{
    auto arg = [](const char *name, const char *description, const char *type,
                  bool required = false, QJsonArray allowed = {}, int minimum = -1,
                  int maximum = -1) {
        QJsonObject o{{QStringLiteral("name"), QString::fromLatin1(name)},
                      {QStringLiteral("description"), QString::fromLatin1(description)},
                      {QStringLiteral("required"), required},
                      {QStringLiteral("type"), QString::fromLatin1(type)}};
        if (!allowed.isEmpty())
            o.insert(QStringLiteral("enum"), allowed);
        if (minimum >= 0)
            o.insert(QStringLiteral("minimum"), minimum);
        if (maximum >= 0)
            o.insert(QStringLiteral("maximum"), maximum);
        return o;
    };
    auto p = [](const char *name, const char *title, const char *desc, QJsonArray arguments) {
        Prompt x;
        x.name = QString::fromLatin1(name);
        x.title = QString::fromLatin1(title);
        x.description = QString::fromLatin1(desc);
        x.arguments = arguments;
        return x;
    };
    QList<Prompt> list;
    list.append(p("optimize_recording", "Optimize recording",
                  "Inspect the hardware, then set a quality-first recording configuration.",
                  QJsonArray{arg("fps", "Optional target frame rate (1-240).", "integer", false,
                                 {}, 1, 240),
                             arg("codec", "Optional preferred codec.", "string", false,
                                 QJsonArray{"h264", "hevc"})}));
    list.append(p("prepare_vr_recording", "Prepare VR recording",
                  "Check WiVRn/OpenXR runtime, headset, game and mirror window, then set the VR profile.",
                  QJsonArray{arg("fps", "Optional target recording frame rate (1-240). Default 60.",
                                 "integer", false, {}, 1, 240),
                             arg("profile", "Optional VR profile name or id to prepare.",
                                 "string")}));
    list.append(p("prepare_streaming", "Prepare streaming",
                  "Check the service, audio, encoder and connection, report readiness, and ask for explicit authorization before going live. Never starts a stream.",
                  QJsonArray()));
    list.append(p("diagnose_audio", "Diagnose audio",
                  "Find microphone, desktop and application routing problems.", QJsonArray()));
    list.append(p("performance_check", "Performance check",
                  "Check CPU, GPU, encoder load and dropped frames.", QJsonArray()));
    return list;
}

QJsonObject Control::promptMessages(const QString &name, const QJsonObject &args,
                                    QString *error) const
{
    if (error)
        error->clear();
    const Prompt *prompt = nullptr;
    const QList<Prompt> all = prompts();
    for (const Prompt &p : all) {
        if (p.name == name) {
            prompt = &p;
            break;
        }
    }
    if (!prompt) {
        if (error)
            *error = QStringLiteral("Prompt not found: %1").arg(name);
        return {};
    }
    QJsonObject props;
    QJsonArray required;
    for (const QJsonValue &v : prompt->arguments) {
        const QJsonObject a = v.toObject();
        const QString argName = a.value(QStringLiteral("name")).toString();
        if (argName.isEmpty())
            continue;
        QJsonObject prop{{QStringLiteral("type"), a.value(QStringLiteral("type")).toString(QStringLiteral("string"))}};
        if (a.contains(QStringLiteral("enum")))
            prop.insert(QStringLiteral("enum"), a.value(QStringLiteral("enum")));
        if (a.contains(QStringLiteral("minimum")))
            prop.insert(QStringLiteral("minimum"), a.value(QStringLiteral("minimum")));
        if (a.contains(QStringLiteral("maximum")))
            prop.insert(QStringLiteral("maximum"), a.value(QStringLiteral("maximum")));
        props.insert(argName, prop);
        if (a.value(QStringLiteral("required")).toBool())
            required.append(argName);
    }
    QJsonObject schema{{QStringLiteral("type"), QStringLiteral("object")},
                       {QStringLiteral("properties"), props},
                       {QStringLiteral("required"), required},
                       {QStringLiteral("additionalProperties"), false}};
    QString argError;
    if (!validateSchema(schema, args, &argError)) {
        if (error)
            *error = QStringLiteral("Invalid arguments for prompt %1: %2").arg(name, argError);
        return {};
    }
    QString text;
    if (name == QStringLiteral("optimize_recording")) {
        text = QStringLiteral(
            "You are controlling Nebula through MCP.\n"
            "1. Call get_encoder_capabilities and get_recording_settings.\n"
            "2. Call get_system_stats to check the GPU and free disk space.\n"
            "3. Choose an encoder the hardware supports. Prefer NVENC and HEVC when available; "
            "use 10-bit only when the capabilities say ten_bit is true and the codec is HEVC. "
            "VA-API detection is probe-only and is not a usable encoder; use software x264/x265 there.\n"
            "4. Call set_recording_settings with the chosen width, height, fps, codec and quality. "
            "Respect the requested fps/codec arguments when the user supplied them. "
            "Use quality mode unless the user gave a bitrate.\n"
            "5. Call get_recording_settings again and report the final values and the reason.\n"
            "Do not start recording unless the user asked for it.");
    } else if (name == QStringLiteral("prepare_vr_recording")) {
        text = QStringLiteral(
            "Prepare Nebula for VR mirror recording.\n"
            "1. Call get_wivrn_status, get_openxr_status, get_headset_status, get_vr_application and "
            "refresh_vr_sources. Report the active runtime, WiVRn state, headset connection, VR game and "
            "detected mirror window honestly. Never claim a headset is connected if it is not.\n"
            "2. Call list_vr_sources. The primary path is desktop mirror capture. If a mirror window is "
            "detected, select it with set_vr_capture_source kind 'mirror' and its window_id. If no window "
            "is reported, explain that the KDE screen sharing picker selects the game window or display "
            "once; do not pretend direct OpenXR capture is available. Direct OpenXR and stereo capture "
            "are unsupported on WiVRn/Monado.\n"
            "3. Call get_vr_capture_settings and set_vr_capture_settings with the requested resolution, "
            "%1 FPS, codec and quality. Check the assessment warnings: if the output is larger than the "
            "source, say clearly that it is upscaled and adds no native detail. A headset refresh rate is "
            "not recording FPS.\n"
            "4. Configure VR audio with get_vr_audio_settings and set_vr_audio_settings if needed. Keep "
            "recording and streaming mixes independent.\n"
            "5. Call get_vr_capture_status and get_vr_performance to verify. Do not start recording unless asked.\n"
            "%2")
                   .arg(args.value(QStringLiteral("fps")).toInt(60))
                   .arg(args.value(QStringLiteral("profile")).toString().trimmed().isEmpty()
                            ? QStringLiteral("No VR profile was specified; keep the current profile if none fits.")
                            : QStringLiteral("If a VR profile named '%1' exists, inspect it with list_vr_profiles "
                                             "and activate it with activate_vr_profile.")
                                  .arg(args.value(QStringLiteral("profile")).toString().trimmed()));
    } else if (name == QStringLiteral("prepare_streaming")) {
        text = QStringLiteral(
            "Prepare Nebula for streaming. This prompt NEVER starts a broadcast.\n"
            "1. Inspect the active destination with get_stream_settings and list_stream_destinations. "
            "If key_configured is false, ask the user to enter the stream key in Nebula; never ask for the key in chat.\n"
            "2. Call get_audio_settings and get_streaming_audio_mix. Check that the microphone and desktop "
            "audio are enabled and that the target applications are included.\n"
            "3. Call get_video_settings with profile 'streaming' and get_stream_encoder_capabilities. "
            "Use H.264 and 1080p unless the service allows more. VA-API is probe-only; do not treat it as usable.\n"
            "4. Call test_stream_connection and report the result.\n"
            "5. Report whether the stream is ready, including the destination and any warnings. "
            "Do not call start_streaming from this preparation workflow. Ask the user for explicit "
            "authorization to go live. Only after the user separately and explicitly authorizes "
            "broadcasting may you call start_streaming as a separate action, then poll get_stream_status "
            "and report dropped frames and bitrate.");
    } else if (name == QStringLiteral("diagnose_audio")) {
        text = QStringLiteral(
            "Diagnose Nebula audio routing.\n"
            "1. Call list_audio_devices and list_audio_applications.\n"
            "2. Call get_audio_settings and get_recording_audio_mix and get_streaming_audio_mix.\n"
            "3. For each profile, check that a microphone and an output are selected. If not, pick the default "
            "devices with set_microphone and get_audio_settings names.\n"
            "4. If the user named an application, find it in list_audio_applications and use set_application_audio "
            "to include or exclude it separately for recording and streaming.\n"
            "5. Report every change and any application that is not running.");
    } else if (name == QStringLiteral("performance_check")) {
        text = QStringLiteral(
            "Check whether Nebula is keeping up.\n"
            "1. Call get_system_stats, get_recording_status, get_stream_status and get_stream_health.\n"
            "2. Compare dropped frames and encoded FPS with the requested FPS.\n"
            "3. If the GPU is near 100%%, the encoder is falling behind or the disk is low, call "
            "get_encoder_capabilities and get_video_settings, then suggest and apply a lower resolution, "
            "frame rate or bitrate with set_video_settings. Ask before changing settings while recording.\n"
            "4. Call get_recent_errors for capture or encoder errors.\n"
            "5. Report the numbers and each change you made.");
    } else {
        return {};
    }
    QJsonObject message;
    message.insert(QStringLiteral("role"), QStringLiteral("user"));
    QJsonObject content;
    content.insert(QStringLiteral("type"), QStringLiteral("text"));
    content.insert(QStringLiteral("text"), text);
    message.insert(QStringLiteral("content"), content);
    return QJsonObject{{QStringLiteral("description"), name},
                       {QStringLiteral("messages"), QJsonArray{message}}};
}

QString Control::instructions() const
{
    return QStringLiteral(
        "Nebula controls the single shared recording/streaming engine. Tools marked read-only work with "
        "read-only permission. Settings changes need controlled permission. Deleting files, "
        "changing the recordings folder, changing credentials and importing profiles need full permission "
        "and user approval in the Nebula application unless an explicitly authorized local test "
        "configuration applies. A tool-supplied confirm flag alone is not user approval. "
        "VA-API is detected for reporting only and is not a usable encoder. Stream keys are never returned. "
        "Preparing a stream never starts it; obtain explicit user authorization before start_streaming. "
        "The screen sharing picker may ask the user to approve a monitor or window the first time. "
        "Start with get_app_status and get_encoder_capabilities before changing video settings.");
}

} // namespace nb
