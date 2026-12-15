// SPDX-License-Identifier: GPL-3.0-or-later
#include "control/Control.h"

#include "app/AppController.h"
#include "app/Models.h"
#include "core/Core.h"
#include "output/MediaSession.h"
#include "overlay/OverlayIpc.h"
#include "output/RecordingIdentity.h"
#include "output/Remux.h"
#include "config/SecretStore.h"
#include "core/TestAuthorization.h"
#include "stream/StreamSupport.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QSysInfo>
#include <QTcpSocket>
#include <QSslSocket>
#include <QThread>
#include <QTimer>
#include <QUrl>

#include <algorithm>

namespace nb {
namespace {

using Permission = Control::Permission;
using Result = Control::Result;

QJsonObject prop(const char *type, const char *description)
{
    return QJsonObject{{QStringLiteral("type"), QString::fromLatin1(type)},
                       {QStringLiteral("description"), QString::fromLatin1(description)}};
}

QJsonObject enumeration(std::initializer_list<const char *> values, const char *description)
{
    QJsonArray a;
    for (const char *v : values)
        a.append(QString::fromLatin1(v));
    QJsonObject o = prop("string", description);
    o.insert(QStringLiteral("enum"), a);
    return o;
}

QJsonObject schema(QJsonObject properties, QStringList required = {})
{
    QJsonObject o;
    o.insert(QStringLiteral("type"), QStringLiteral("object"));
    o.insert(QStringLiteral("properties"), properties);
    if (!required.isEmpty())
        o.insert(QStringLiteral("required"), QJsonArray::fromStringList(required));
    o.insert(QStringLiteral("additionalProperties"), false);
    return o;
}

QJsonObject videoOnly(const QJsonObject &args)
{
    static const QStringList keys{
        QStringLiteral("width"), QStringLiteral("height"), QStringLiteral("fps"),
        QStringLiteral("codec"), QStringLiteral("ten_bit"), QStringLiteral("color_format"), QStringLiteral("range"),
        QStringLiteral("cursor"), QStringLiteral("bitrate_mode"), QStringLiteral("quality"),
        QStringLiteral("bitrate_kbps"), QStringLiteral("min_bitrate_kbps"),
        QStringLiteral("max_bitrate_kbps"), QStringLiteral("encoder"),
        QStringLiteral("keyframe_seconds"), QStringLiteral("max_file_size_mb"),
        QStringLiteral("scaling"), QStringLiteral("encoder_preset"),
        QStringLiteral("custom_options"), QStringLiteral("crop_left"), QStringLiteral("crop_top"),
        QStringLiteral("crop_right"), QStringLiteral("crop_bottom"),
        QStringLiteral("aspect_ratio"), QStringLiteral("crop")};
    QJsonObject o;
    for (auto it = args.begin(); it != args.end(); ++it) {
        if (keys.contains(it.key()))
            o.insert(it.key(), it.value());
    }
    return o;
}

QString vrSlug(const QString &name)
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

QString permissionLabel(Control::Permission p)
{
    switch (p) {
    case Control::Permission::ReadOnly: return QStringLiteral("read-only");
    case Control::Permission::Controlled: return QStringLiteral("controlled");
    case Control::Permission::Full: return QStringLiteral("full");
    }
    return QStringLiteral("controlled");
}

QJsonObject sessionStats(Control *c, const MediaSession::Stats &s, bool active, bool paused)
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
    const bool streamUrl = s.path.contains(QStringLiteral("://"));
    o.insert(QStringLiteral("path"), streamUrl ? QString() : s.path);
    o.insert(QStringLiteral("state"), c->sanitizeText(s.state));
    o.insert(QStringLiteral("error"), c->sanitizeText(s.error));
    o.insert(QStringLiteral("note"), c->sanitizeText(s.note));
    o.insert(QStringLiteral("width"), s.size.isValid() ? s.size.width() : 0);
    o.insert(QStringLiteral("height"), s.size.isValid() ? s.size.height() : 0);
    return o;
}

QJsonObject withoutStreamKey(QJsonObject settings)
{
    if (settings.contains(QStringLiteral("stream"))) {
        QJsonObject stream = settings.value(QStringLiteral("stream")).toObject();
        // A custom RTMP URL can contain the stream key in its path, query or
        // userinfo. Exported compatibility snapshots carry no stream URL at all.
        stream.remove(QStringLiteral("stream_key"));
        stream.remove(QStringLiteral("server_url"));
        if (stream.contains(QStringLiteral("destinations"))) {
            QJsonArray dests = stream.value(QStringLiteral("destinations")).toArray();
            for (int i = 0; i < dests.size(); ++i) {
                QJsonObject d = dests.at(i).toObject();
                d.remove(QStringLiteral("stream_key"));
                d.remove(QStringLiteral("streamKey"));
                d.remove(QStringLiteral("server_url"));
                dests.replace(i, d);
            }
            stream.insert(QStringLiteral("destinations"), dests);
        }
        settings.insert(QStringLiteral("stream"), stream);
    }
    return settings;
}

QJsonObject merge(QJsonObject a, const QJsonObject &b)
{
    for (auto it = b.begin(); it != b.end(); ++it)
        a.insert(it.key(), it.value());
    return a;
}

QJsonObject videoProps()
{
    return QJsonObject{
        {QStringLiteral("width"), prop("integer", "Output width in pixels, 16-8192, even.")},
        {QStringLiteral("height"), prop("integer", "Output height in pixels, 16-4320, even.")},
        {QStringLiteral("fps"), prop("integer", "Frame rate, 1-240.")},
        {QStringLiteral("codec"), enumeration({"h264", "hevc"}, "Video codec.")},
        {QStringLiteral("ten_bit"), prop("boolean", "10-bit colour. HEVC only, needs a 10-bit encoder.")},
        {QStringLiteral("color_format"), enumeration({"yuv420p", "p010le", "yuv420p10le"}, "Pixel format. p010le/yuv420p10le require 10-bit HEVC.")},
        {QStringLiteral("range"), enumeration({"limited", "full"}, "Colour range.")},
        {QStringLiteral("cursor"), prop("boolean", "Include the mouse pointer in the capture.")},
        {QStringLiteral("bitrate_mode"), enumeration({"quality", "auto", "cbr", "vbr", "manual"}, "Rate control mode. Quality uses CQP/CRF, cbr a fixed rate, vbr a target with a maximum.")},
        {QStringLiteral("quality"), enumeration({"small", "balanced", "high", "maximum"}, "Quality preset.")},
        {QStringLiteral("bitrate_kbps"), prop("integer", "Target bitrate in kbps, 100-100000.")},
        {QStringLiteral("min_bitrate_kbps"), prop("integer", "Minimum bitrate in kbps, 0 = derive.")},
        {QStringLiteral("max_bitrate_kbps"), prop("integer", "Maximum bitrate in kbps, 0 = no limit.")},
        {QStringLiteral("encoder"), enumeration({"auto", "hardware", "software"}, "Encoder preference.")},
        {QStringLiteral("keyframe_seconds"), prop("integer", "Keyframe interval, 1-10 seconds.")},
        {QStringLiteral("max_file_size_mb"), prop("integer", "Split the recording at this size in MB, 0 = off.")},
        {QStringLiteral("scaling"), enumeration({"nearest", "bilinear", "bicubic", "lanczos"}, "Scaling filter when the capture size differs from the output.")},
        {QStringLiteral("encoder_preset"), prop("string", "Encoder preset: auto, NVENC p1-p7, or an x264/x265 preset name.")},
        {QStringLiteral("custom_options"), prop("string", "Safe encoder options as key=value pairs separated by ';'. Rate control keys are rejected.")},
        {QStringLiteral("crop_left"), prop("integer", "Left crop in pixels.")},
        {QStringLiteral("crop_top"), prop("integer", "Top crop in pixels.")},
        {QStringLiteral("crop_right"), prop("integer", "Right crop in pixels.")},
        {QStringLiteral("crop_bottom"), prop("integer", "Bottom crop in pixels.")},
        {QStringLiteral("aspect_ratio"), enumeration({"source", "16:9", "16:10", "4:3", "1:1", "21:9"}, "Output aspect ratio, or source to keep the capture ratio.")},
        {QStringLiteral("crop"), prop("object", "Crop object with left, top, right, bottom and aspect_ratio.")},
    };
}

QJsonObject audioSettingProps()
{
    return QJsonObject{
        {QStringLiteral("profile"), enumeration({"recording", "streaming", "both"}, "Which audio mix to change.")},
        {QStringLiteral("mic_node"), prop("string", "Microphone node name or display name. Empty clears it.")},
        {QStringLiteral("mic_enabled"), prop("boolean", "Use the microphone in this mix.")},
        {QStringLiteral("mic_volume"), prop("number", "Microphone volume, 0.0-2.0.")},
        {QStringLiteral("mic_muted"), prop("boolean", "Mute the microphone without changing its enable flag.")},
        {QStringLiteral("mic_monitor"), prop("boolean", "Monitor the processed microphone on the selected output.")},
        {QStringLiteral("mic_monitor_volume"), prop("number", "Monitoring volume, 0.0-2.0.")},
        {QStringLiteral("mic_gain_db"), prop("number", "Input gain in dB, -24 to 24.")},
        {QStringLiteral("mic_noise_suppression"), prop("boolean", "Enable built-in adaptive noise reduction.")},
        {QStringLiteral("mic_noise_gate_enabled"), prop("boolean", "Enable the noise gate.")},
        {QStringLiteral("mic_noise_gate_threshold_db"), prop("number", "Noise gate threshold in dB, -80 to 0.")},
        {QStringLiteral("mic_compressor_enabled"), prop("boolean", "Enable the compressor.")},
        {QStringLiteral("mic_compressor_threshold_db"), prop("number", "Compressor threshold in dB, -60 to 0.")},
        {QStringLiteral("mic_compressor_ratio"), prop("number", "Compressor ratio, 1-20.")},
        {QStringLiteral("mic_channel"), enumeration({"stereo", "mono", "left", "right"}, "Microphone channel selection.")},
        {QStringLiteral("output_node"), prop("string", "Desktop audio output node name or label.")},
        {QStringLiteral("desktop_enabled"), prop("boolean", "Use desktop audio in this mix.")},
        {QStringLiteral("desktop_volume"), prop("number", "Desktop audio volume, 0.0-2.0.")},
        {QStringLiteral("desktop_muted"), prop("boolean", "Mute desktop audio without changing its enable flag.")},
        {QStringLiteral("apps_enabled"), prop("boolean", "Use application audio in this mix.")},
        {QStringLiteral("apps_volume"), prop("number", "Application bus volume, 0.0-2.0.")},
        {QStringLiteral("apps_muted"), prop("boolean", "Mute the whole application bus.")},
        {QStringLiteral("apps_follow_default"), prop("boolean", "Legacy alias: true means all except excluded, false means only selected.")},
        {QStringLiteral("app_mode"), enumeration({"include_selected", "exclude_selected", "capture_all", "include", "exclude", "all"}, "Application routing mode.")},
        {QStringLiteral("audio_codec"), enumeration({"aac", "opus"}, "Audio codec for this output.")},
        {QStringLiteral("audio_sample_rate"), QJsonObject{{"type", "integer"}, {"enum", QJsonArray{44100, 48000}}, {"description", "Audio sample rate in Hz: 44100 or 48000."}}},
        {QStringLiteral("audio_channels"), prop("integer", "Audio channels: 1 mono or 2 stereo.")},
        {QStringLiteral("audio_bitrate_kbps"), prop("integer", "Audio bitrate in kbit/s (AAC 32-512, Opus 16-512).")},
        {QStringLiteral("track_count"), prop("integer", "Recording tracks, 1-4. Ignored for streaming.")},
        {QStringLiteral("tracks"), prop("array", "Track list: [{name,enabled,volume,muted,desktop,mic,apps,app_names}, ...].")},
    };
}

QJsonObject appAudioProps()
{
    return QJsonObject{
        {QStringLiteral("app"), prop("string", "Application name, application id, display name or node name.")},
        {QStringLiteral("node"), prop("string", "Optional PipeWire node name to pick one stream.")},
        {QStringLiteral("profile"), enumeration({"recording", "streaming", "both"}, "Which mix to change.")},
        {QStringLiteral("enabled"), prop("boolean", "Include the application in the mix.")},
        {QStringLiteral("volume"), prop("number", "Application volume, 0.0-2.0.")},
        {QStringLiteral("mute"), prop("boolean", "Mute or unmute without excluding the application.")},
        {QStringLiteral("muted"), prop("boolean", "Alias for mute.")},
    };
}

QJsonObject mixPatchProps()
{
    QJsonObject p = audioSettingProps();
    p.remove(QStringLiteral("profile"));
    return p;
}

void add(QList<Control::Tool> *list, const char *name, const char *description, Permission p,
         bool destructive, const QJsonObject &input)
{
    Control::Tool t;
    t.name = QString::fromLatin1(name);
    t.description = QString::fromLatin1(description);
    t.minimum = p;
    t.destructive = destructive;
    t.inputSchema = input;
    list->append(t);
}


} // namespace

class ControlTools {
public:
    static QList<Control::Tool> tools()
    {
        QList<Control::Tool> l;
        const QJsonObject none = schema({});
        add(&l, "get_app_status", "Full application state: recording, streaming, capture, client.", Permission::ReadOnly, false, none);
        add(&l, "get_system_stats", "CPU, memory, GPU, encoder and disk statistics.", Permission::ReadOnly, false, none);
        add(&l, "get_capture_status", "Current capture source and preview state.", Permission::ReadOnly, false, none);
        add(&l, "get_encoder_capabilities", "Hardware encoders and the limits they impose.", Permission::ReadOnly, false, none);
        add(&l, "get_diagnostics", "Caps, devices, paths, VR and MCP state for troubleshooting.", Permission::ReadOnly, false, none);
        add(&l, "get_recent_errors", "Warning and error lines from the Nebula log.",
            Permission::ReadOnly, false, schema({{QStringLiteral("limit"), prop("integer", "How many lines, 1-200. Default 20.")}}));

        add(&l, "start_recording", "Start recording the active source with the current recording settings.", Permission::Controlled, false, none);
        add(&l, "stop_recording", "Stop recording and finalise the file.", Permission::Controlled, false, none);
        add(&l, "pause_recording", "Pause the recording. Capture stays warm and file time is excluded.", Permission::Controlled, false, none);
        add(&l, "resume_recording", "Resume a paused recording.", Permission::Controlled, false, none);
        add(&l, "get_recording_status", "Timer, size, bitrate, encoder, dropped frames and file.", Permission::ReadOnly, false, none);
        add(&l, "get_recording_settings", "Recording video, source, destination, container and tracks.", Permission::ReadOnly, false, none);
        add(&l, "set_recording_settings", "Change recording video, container, filename and destination. Validated against the GPU; never changes streaming settings. Changing destination needs full permission, confirm=true and user approval.",
            Permission::Controlled, false,
            schema(merge(videoProps(), {{QStringLiteral("destination"), prop("string", "Recordings folder, e.g. ~/Videos/Nebula. Changing it needs full permission, confirm=true and user approval.")},
                                        {QStringLiteral("confirm"), prop("boolean", "Confirm a recordings-folder change.")},
                                        {QStringLiteral("container"), enumeration({"mkv", "mp4"}, "Recording container.")},
                                        {QStringLiteral("filename_template"), prop("string", "Name template: {date}, {time}, {codec}, {resolution}, {fps}.")},
                                        {QStringLiteral("date_format"), prop("string", "Qt date format for {date}.")},
                                        {QStringLiteral("time_format"), prop("string", "Qt time format for {time}.")},
                                        {QStringLiteral("mp4_copy"), prop("boolean", "Alias for container=mp4 when true.")}})));
        add(&l, "list_recordings", "List and search recognized Nebula recordings in the recordings folder. Unrelated files are not listed as recordings.",
            Permission::ReadOnly, false,
            schema({{QStringLiteral("limit"), prop("integer", "Maximum rows, default 20, max 200.")},
                    {QStringLiteral("search"), prop("string", "Filter by file name or codec.")},
                    {QStringLiteral("sort"), enumeration({"date", "size", "duration", "name"}, "Sort field. Default date.")},
                    {QStringLiteral("descending"), prop("boolean", "Newest or largest first. Default true.")}}));
        add(&l, "get_recording_directory", "Recordings folder, free space, filename rules and cleanup preference.",
            Permission::ReadOnly, false, none);
        add(&l, "set_recording_directory", "Change the recordings folder or filename and cleanup preferences. Needs full permission, confirm=true and trusted user approval to change the folder. Never deletes or moves recordings.",
            Permission::Full, true,
            schema({{QStringLiteral("directory"), prop("string", "New recordings folder, e.g. ~/Videos/Nebula. Needs full permission, confirm=true and user approval.")},
                    {QStringLiteral("confirm"), prop("boolean", "Confirm a recordings-folder change after the user agrees.")},
                    {QStringLiteral("filename_template"), prop("string", "Name template. Tokens: {date}, {time}, {codec}, {resolution}, {fps}.")},
                    {QStringLiteral("date_format"), prop("string", "Qt date format for {date}, e.g. yyyy-MM-dd.")},
                    {QStringLiteral("time_format"), prop("string", "Qt time format for {time}, e.g. HH-mm-ss.")},
                    {QStringLiteral("low_space_warning_gb"), prop("integer", "Warn below this many free GB, 1-1000.")},
                    {QStringLiteral("auto_cleanup"), prop("boolean", "Remember a cleanup preference. Never deletes files by itself.")},
                    {QStringLiteral("cleanup_keep_days"), prop("integer", "Age for a suggested cleanup, 1-3650 days.")}}));
        add(&l, "estimate_recording_size", "Estimate the file size for a duration from the real encoder plan.",
            Permission::ReadOnly, false,
            schema(merge({{QStringLiteral("duration_seconds"), prop("number", "Recording length in seconds. Default 60.")},
                          {QStringLiteral("duration_minutes"), prop("number", "Alternative length in minutes.")},
                          {QStringLiteral("profile"), enumeration({"recording", "streaming", "vr"}, "Profile to estimate. Default recording.")}},
                         videoProps())));
        add(&l, "get_recording_info", "Probe one recognized recording and return its container metadata.",
            Permission::ReadOnly, false,
            schema({{QStringLiteral("path"), prop("string", "File name or absolute path directly inside the recordings folder.")}},
                   {QStringLiteral("path")}));
        add(&l, "rename_recording", "Rename a recognized Nebula recording in place. Active recordings, symlinks and unrelated files are rejected.",
            Permission::Controlled, false,
            schema({{QStringLiteral("path"), prop("string", "Recording to rename.")},
                    {QStringLiteral("new_name"), prop("string", "New base name without folders.")}},
                   {QStringLiteral("path"), QStringLiteral("new_name")}));
        add(&l, "delete_recording", "Permanently delete a recognized Nebula recording. Needs full permission, confirm=true and trusted user approval. Unrelated files, symlinks, active recordings and invalid media are rejected.",
            Permission::Full, true,
            schema({{QStringLiteral("path"), prop("string", "Recognized recording to delete.")},
                    {QStringLiteral("confirm"), prop("boolean", "Must be true after the user agrees. The desktop app also asks for approval.")}},
                   {QStringLiteral("path")}));

        add(&l, "get_stream_status", "Stream state, bitrate, dropped frames and uptime.", Permission::ReadOnly, false, none);
        add(&l, "get_stream_settings", "Streaming service, video and audio settings. The key is never returned.", Permission::ReadOnly, false, none);
        add(&l, "set_stream_settings", "Change the streaming service, active destination, URL, video settings, reconnect or key.",
            Permission::Controlled, false,
            schema(merge(videoProps(), {{QStringLiteral("provider"), enumeration({"youtube", "twitch", "custom"}, "Streaming service for the active destination.")},
                                        {QStringLiteral("server_url"), prop("string", "Custom RTMP or RTMPS URL. Empty uses the provider default.")},
                                        {QStringLiteral("stream_key"), prop("string", "New stream key. Never returned. Needs full permission and confirm=true.")},
                                        {QStringLiteral("clear_stream_key"), prop("boolean", "Remove the stored key. Needs confirm=true.")},
                                        {QStringLiteral("preview"), prop("boolean", "Keep the local preview running.")},
                                        {QStringLiteral("auto_reconnect"), prop("boolean", "Reconnect when the connection drops.")},
                                        {QStringLiteral("reconnect_max_attempts"), prop("integer", "Maximum automatic reconnect attempts (0-50).")},
                                        {QStringLiteral("reconnect_initial_delay_ms"), prop("integer", "First reconnect delay in milliseconds.")},
                                        {QStringLiteral("reconnect_max_delay_ms"), prop("integer", "Maximum reconnect delay in milliseconds.")},
                                        {QStringLiteral("auto_bitrate_min_kbps"), prop("integer", "Minimum target for automatic bitrate in kbit/s.")},
                                        {QStringLiteral("auto_bitrate_max_kbps"), prop("integer", "Maximum target for automatic bitrate, 0 = destination limit.")},
                                        {QStringLiteral("confirm"), prop("boolean", "Confirm a credential change.")}})));
        add(&l, "start_streaming", "Start streaming to the active destination.", Permission::Controlled, false, none);
        add(&l, "stop_streaming", "Stop the live stream or cancel automatic reconnection.", Permission::Controlled, false, none);
        add(&l, "get_stream_health", "Dropped-frame ratio, bitrate and a health verdict.", Permission::ReadOnly, false, none);
        add(&l, "test_stream_connection", "Open a TCP/TLS connection to a destination endpoint. Never sends the key.",
            Permission::ReadOnly, false,
            schema({{QStringLiteral("destination_id"), prop("string", "Saved destination id. Default active destination.")},
                    {QStringLiteral("id"), prop("string", "Alias for destination_id.")}}));
        add(&l, "get_stream_statistics", "Streaming session counters, bitrates, stability and dropped-frame breakdown.", Permission::ReadOnly, false, none);
        add(&l, "get_stream_network_status", "Upload rate, target, network stability, backpressure and reconnection state.", Permission::ReadOnly, false, none);
        add(&l, "get_stream_dropped_frames", "Separate network drops, encoder drops, encoder lag and capture drops.", Permission::ReadOnly, false, none);
        add(&l, "get_stream_encoder_status", "Actual encoder in use, encode timing, FPS, lag and hardware capabilities.", Permission::ReadOnly, false, none);
        add(&l, "get_stream_connection_status", "Live, connecting, reconnecting or error state with destination and attempt count.", Permission::ReadOnly, false, none);
        add(&l, "get_stream_errors", "Recent streaming errors with credentials redacted.", Permission::ReadOnly, false, none);
        add(&l, "get_stream_encoder_capabilities", "Hardware and software encoders, streaming codecs and destination limits.", Permission::ReadOnly, false, none);
        add(&l, "list_stream_destinations", "Saved streaming destinations with active selection and key status. Keys are never returned.", Permission::ReadOnly, false, none);
        add(&l, "get_stream_destination", "One saved streaming destination, or the active one when id is omitted.", Permission::ReadOnly, false,
            schema({{QStringLiteral("id"), prop("string", "Destination id or name. Default active destination.")}}));
        add(&l, "create_stream_destination", "Save a YouTube, Twitch or custom RTMP/RTMPS destination. A stream key needs full permission and confirm=true.",
            Permission::Controlled, false,
            schema({{QStringLiteral("name"), prop("string", "Destination name.")},
                    {QStringLiteral("provider"), enumeration({"youtube", "twitch", "custom"}, "Provider. Default custom when a URL is given, otherwise youtube.")},
                    {QStringLiteral("server_url"), prop("string", "RTMP or RTMPS URL. Empty uses the provider default.")},
                    {QStringLiteral("stream_key"), prop("string", "Stream key. Never returned. Needs full permission and confirm=true.")},
                    {QStringLiteral("supports_hevc"), prop("boolean", "Enable Enhanced RTMP HEVC for a custom server. Default false.")},
                    {QStringLiteral("activate"), prop("boolean", "Make this the active destination. Default false.")},
                    {QStringLiteral("confirm"), prop("boolean", "Confirm storing a stream key.")}},
                   {QStringLiteral("name")}));
        add(&l, "update_stream_destination", "Change a saved destination name, server, provider, HEVC flag or replace/clear its key.",
            Permission::Controlled, false,
            schema({{QStringLiteral("id"), prop("string", "Destination id or name.")},
                    {QStringLiteral("name"), prop("string", "New name.")},
                    {QStringLiteral("provider"), enumeration({"youtube", "twitch", "custom"}, "Provider.")},
                    {QStringLiteral("server_url"), prop("string", "New RTMP or RTMPS URL. Empty keeps the current server.")},
                    {QStringLiteral("stream_key"), prop("string", "Replacement stream key. Never returned. Needs full permission and confirm=true.")},
                    {QStringLiteral("clear_key"), prop("boolean", "Remove the stored key. Needs full permission and confirm=true.")},
                    {QStringLiteral("supports_hevc"), prop("boolean", "Enhanced RTMP HEVC flag for custom servers.")},
                    {QStringLiteral("confirm"), prop("boolean", "Confirm a credential change.")}},
                   {QStringLiteral("id")}));
        add(&l, "delete_stream_destination", "Delete a saved streaming destination and its stored credential. Needs full permission and confirm=true.",
            Permission::Full, true,
            schema({{QStringLiteral("id"), prop("string", "Destination id or name.")},
                    {QStringLiteral("confirm"), prop("boolean", "Must be true after the user agrees.")}},
                   {QStringLiteral("id")}));
        add(&l, "set_active_stream_destination", "Switch the active destination without re-entering credentials. Applies to the next stream while live.",
            Permission::Controlled, false,
            schema({{QStringLiteral("id"), prop("string", "Destination id or name.")}}, {QStringLiteral("id")}));
        add(&l, "set_stream_bitrate", "Set streaming target bitrate (and optional VBR min/max). Validated against the destination.",
            Permission::Controlled, false,
            schema({{QStringLiteral("bitrate_kbps"), prop("integer", "Target bitrate in kbit/s.")},
                    {QStringLiteral("min_bitrate_kbps"), prop("integer", "Optional VBR minimum in kbit/s.")},
                    {QStringLiteral("max_bitrate_kbps"), prop("integer", "Optional VBR maximum in kbit/s.")}},
                   {QStringLiteral("bitrate_kbps")}));
        add(&l, "set_stream_resolution", "Set streaming resolution. Validated against the encoder and destination limits.",
            Permission::Controlled, false,
            schema({{QStringLiteral("width"), prop("integer", "Streaming width.")},
                    {QStringLiteral("height"), prop("integer", "Streaming height.")}},
                   {QStringLiteral("width"), QStringLiteral("height")}));
        add(&l, "set_stream_fps", "Set streaming frame rate. Validated against hardware capabilities.",
            Permission::Controlled, false,
            schema({{QStringLiteral("fps"), prop("integer", "Frames per second.")}}, {QStringLiteral("fps")}));
        add(&l, "set_stream_codec", "Select H.264 or HEVC when the destination and encoder both support it.",
            Permission::Controlled, false,
            schema({{QStringLiteral("codec"), enumeration({"h264", "hevc"}, "Video codec.")}}, {QStringLiteral("codec")}));
        add(&l, "set_stream_bitrate_mode", "Select automatic, constant or variable streaming bitrate.",
            Permission::Controlled, false,
            schema({{QStringLiteral("mode"), enumeration({"auto", "cbr", "vbr"}, "Bitrate mode.")}}, {QStringLiteral("mode")}));
        add(&l, "set_stream_audio_source", "Enable, mute, set the device or set the volume of one source in the streaming mix only; the recording mix stays unchanged.",
            Permission::Controlled, false,
            schema({{QStringLiteral("source"), enumeration({"mic", "desktop", "apps", "application"}, "Source bus or one application.")},
                    {QStringLiteral("app"), prop("string", "Application name when source is application.")},
                    {QStringLiteral("device"), prop("string", "Microphone or output device node/label for mic or desktop.")},
                    {QStringLiteral("enabled"), prop("boolean", "Enable or disable the source in the stream.")},
                    {QStringLiteral("muted"), prop("boolean", "Mute or unmute the source in the stream.")},
                    {QStringLiteral("volume"), prop("number", "Volume 0.0-2.0.")}},
                   {QStringLiteral("source")}));
        add(&l, "set_stream_audio_volume", "Set the volume of mic, desktop, apps or one application in the streaming mix only; the recording mix stays unchanged.",
            Permission::Controlled, false,
            schema({{QStringLiteral("source"), enumeration({"mic", "desktop", "apps", "application"}, "Source bus or one application.")},
                    {QStringLiteral("app"), prop("string", "Application name when source is application.")},
                    {QStringLiteral("volume"), prop("number", "Volume 0.0-2.0.")}},
                   {QStringLiteral("source"), QStringLiteral("volume")}));
        add(&l, "set_stream_audio_exclusions", "Exclude applications from the streaming mix only; the recording mix stays unchanged.",
            Permission::Controlled, false,
            schema({{QStringLiteral("excluded"), prop("array", "Application names to exclude from the stream.")}},
                   {QStringLiteral("excluded")}));
        add(&l, "list_stream_presets", "Built-in and custom streaming presets with compatibility notes.", Permission::ReadOnly, false, none);
        add(&l, "apply_stream_preset", "Apply a streaming preset only if destination and hardware support it. Never silently changes values.",
            Permission::Controlled, false,
            schema({{QStringLiteral("id"), prop("string", "Preset id or name.")}}, {QStringLiteral("id")}));
        add(&l, "save_stream_preset", "Save the current streaming video settings as a named custom preset.",
            Permission::Controlled, false,
            schema({{QStringLiteral("name"), prop("string", "Preset name.")}}, {QStringLiteral("name")}));
        add(&l, "delete_stream_preset", "Delete a custom streaming preset.",
            Permission::Controlled, false,
            schema({{QStringLiteral("name"), prop("string", "Preset id or name.")}}, {QStringLiteral("name")}));

        // ------------------------------------------------- Phase 5 independent outputs
        add(&l, "start_recording_and_streaming", "Start recording and streaming together. Reports each output separately; one can fail while the other runs.", Permission::Controlled, false, none);
        add(&l, "get_output_status", "Separate recording and streaming status plus shared capture state.", Permission::ReadOnly, false, none);
        add(&l, "get_output_statistics", "Separate recording and streaming counters, bitrates, FPS and dropped-frame percentages.", Permission::ReadOnly, false, none);
        add(&l, "get_resource_usage", "CPU, memory, GPU, GPU encoder, disk write, network upload, capture and output FPS and load warnings.", Permission::ReadOnly, false, none);
        add(&l, "get_encoder_status", "Active and planned encoders for recording and streaming, capabilities and GPU encoder utilization.", Permission::ReadOnly, false, none);
        add(&l, "get_recording_errors", "Recent recording errors with kind and time; streaming errors are kept separately.", Permission::ReadOnly, false, none);
        add(&l, "get_output_profiles", "Built-in and custom recording profiles, streaming profiles and combined profiles.", Permission::ReadOnly, false, none);
        add(&l, "set_recording_profile", "Apply a recording-only profile. Never changes streaming settings.",
            Permission::Controlled, false,
            schema({{QStringLiteral("profile"), prop("string", "Recording profile id or name.")}}, {QStringLiteral("profile")}));
        add(&l, "set_streaming_profile", "Apply a streaming-only profile. Never changes recording settings.",
            Permission::Controlled, false,
            schema({{QStringLiteral("profile"), prop("string", "Streaming profile id or name.")}}, {QStringLiteral("profile")}));
        add(&l, "set_combined_profile", "Apply a combined recording and streaming profile, or a saved full profile.",
            Permission::Controlled, false,
            schema({{QStringLiteral("profile"), prop("string", "Combined profile name or id.")}}, {QStringLiteral("profile")}));
        add(&l, "check_output_feasibility", "Check whether the current or proposed recording and streaming settings fit the hardware and resources. Does not change settings or start outputs.",
            Permission::ReadOnly, false,
            schema({{QStringLiteral("recording_width"), prop("integer", "Optional proposed recording width.")},
                    {QStringLiteral("recording_height"), prop("integer", "Optional proposed recording height.")},
                    {QStringLiteral("recording_fps"), prop("integer", "Optional proposed recording FPS.")},
                    {QStringLiteral("recording_codec"), enumeration({"h264", "hevc"}, "Optional proposed recording codec.")},
                    {QStringLiteral("streaming_width"), prop("integer", "Optional proposed streaming width.")},
                    {QStringLiteral("streaming_height"), prop("integer", "Optional proposed streaming height.")},
                    {QStringLiteral("streaming_fps"), prop("integer", "Optional proposed streaming FPS.")},
                    {QStringLiteral("streaming_codec"), enumeration({"h264", "hevc"}, "Optional proposed streaming codec.")},
                    {QStringLiteral("require_key"), prop("boolean", "Treat a missing stream key as blocking. Default false.")}}));
        add(&l, "get_output_diagnostics", "Combined diagnostics for both outputs: status, resources, feasibility, encoders and separate errors.", Permission::ReadOnly, false, none);

        add(&l, "get_audio_status", "Audio channel count, devices, mixes and current levels.", Permission::ReadOnly, false, none);
        add(&l, "list_audio_devices", "Microphones, audio outputs and default devices.", Permission::ReadOnly, false, none);
        add(&l, "list_audio_applications", "Running audio applications with both mixes and levels.", Permission::ReadOnly, false, none);
        add(&l, "get_audio_settings", "Both independent audio mixes and track layout.", Permission::ReadOnly, false, none);
        add(&l, "set_audio_settings", "Change microphone, output, bus volumes and tracks for one or both mixes.",
            Permission::Controlled, false, schema(audioSettingProps()));
        add(&l, "set_application_audio", "Include, exclude, mute or set the volume of an application separately per mix.",
            Permission::Controlled, false, schema(appAudioProps(), {QStringLiteral("app")}));
        add(&l, "set_application_volume", "Set one application's recording or streaming volume. 0 mutes it.",
            Permission::Controlled, false,
            schema({{QStringLiteral("app"), prop("string", "Application name.")},
                    {QStringLiteral("profile"), enumeration({"recording", "streaming", "both"}, "Mix to change.")},
                    {QStringLiteral("volume"), prop("number", "0.0-2.0. Use 0 to mute.")},
                    {QStringLiteral("node"), prop("string", "Optional PipeWire node name.")}},
                   {QStringLiteral("app")}));
        add(&l, "set_microphone", "Select a microphone for one or both mixes.",
            Permission::Controlled, false,
            schema({{QStringLiteral("profile"), enumeration({"recording", "streaming", "both"}, "Mix to change.")},
                    {QStringLiteral("device"), prop("string", "Microphone node name or label.")},
                    {QStringLiteral("enabled"), prop("boolean", "Enable the microphone.")},
                    {QStringLiteral("volume"), prop("number", "0.0-2.0.")}},
                   {QStringLiteral("device")}));
        add(&l, "set_audio_exclusions", "Exclude a list of applications, include all other running applications.",
            Permission::Controlled, false,
            schema({{QStringLiteral("profile"), enumeration({"recording", "streaming", "both"}, "Mix to change.")},
                    {QStringLiteral("excluded"), prop("array", "Application names to exclude.")}},
                   {QStringLiteral("excluded")}));
        add(&l, "get_recording_audio_mix", "Recording microphone, desktop and application routing.", Permission::ReadOnly, false, none);
        add(&l, "get_streaming_audio_mix", "Streaming microphone, desktop and application routing.", Permission::ReadOnly, false, none);
        add(&l, "get_audio_device", "Details for one input or output device, or all devices when device is omitted.",
            Permission::ReadOnly, false,
            schema({{QStringLiteral("device"), prop("string", "Device node name or label. Omit for all devices.")},
                    {QStringLiteral("kind"), enumeration({"input", "output", "microphone", "speaker"}, "Optional device kind filter.")}}));
        add(&l, "set_audio_input_device", "Select a microphone for recording, streaming or both. Validated against PipeWire.",
            Permission::Controlled, false,
            schema({{QStringLiteral("device"), prop("string", "Microphone node name or label.")},
                    {QStringLiteral("profile"), enumeration({"recording", "streaming", "both"}, "Mix to change. Default both.")}},
                   {QStringLiteral("device")}));
        add(&l, "set_audio_output_device", "Select the output used for desktop capture. Never changes the system default unless make_default=true.",
            Permission::Controlled, false,
            schema({{QStringLiteral("device"), prop("string", "Output node name or label.")},
                    {QStringLiteral("profile"), enumeration({"recording", "streaming", "both"}, "Mix to change. Default both.")},
                    {QStringLiteral("make_default"), prop("boolean", "Also ask PipeWire to change the system default output. Default false.")}},
                   {QStringLiteral("device")}));
        add(&l, "refresh_audio_devices", "Refresh PipeWire devices, applications and defaults.", Permission::ReadOnly, false, none);
        add(&l, "get_application_audio", "Full routing state for one running or saved application.",
            Permission::ReadOnly, false,
            schema({{QStringLiteral("app"), prop("string", "Application name, application id or node.")},
                    {QStringLiteral("node"), prop("string", "Optional stream node name.")}},
                   {QStringLiteral("app")}));
        add(&l, "set_application_mute", "Mute or unmute one application separately for recording and streaming.",
            Permission::Controlled, false,
            schema({{QStringLiteral("app"), prop("string", "Application name or app id.")},
                    {QStringLiteral("node"), prop("string", "Optional PipeWire node name.")},
                    {QStringLiteral("profile"), enumeration({"recording", "streaming", "both"}, "Mix to change. Default both.")},
                    {QStringLiteral("muted"), prop("boolean", "True mutes, false unmutes.")},
                    {QStringLiteral("mute"), prop("boolean", "Alias for muted.")}},
                   {QStringLiteral("app")}));
        add(&l, "set_recording_audio_mix", "Change the recording mixer, microphone processing, application mode and audio quality.",
            Permission::Controlled, false, schema(mixPatchProps()));
        add(&l, "set_streaming_audio_mix", "Change the streaming mixer, microphone processing, application mode and audio quality independently.",
            Permission::Controlled, false, schema(mixPatchProps()));
        add(&l, "set_audio_source_volume", "Set volume for mic, desktop, apps or one application in one mix.",
            Permission::Controlled, false,
            schema({{QStringLiteral("source"), enumeration({"mic", "desktop", "apps", "application"}, "Source bus or one application.")},
                    {QStringLiteral("volume"), prop("number", "Volume 0.0-2.0.")},
                    {QStringLiteral("profile"), enumeration({"recording", "streaming", "both"}, "Mix to change. Default both.")},
                    {QStringLiteral("app"), prop("string", "Application name when source is application.")},
                    {QStringLiteral("node"), prop("string", "Optional application stream node.")}},
                   {QStringLiteral("source"), QStringLiteral("volume")}));
        add(&l, "set_audio_source_enabled", "Enable or disable mic, desktop, apps or one application in one mix.",
            Permission::Controlled, false,
            schema({{QStringLiteral("source"), enumeration({"mic", "desktop", "apps", "application"}, "Source bus or one application.")},
                    {QStringLiteral("enabled"), prop("boolean", "True includes/enables, false excludes/disables.")},
                    {QStringLiteral("profile"), enumeration({"recording", "streaming", "both"}, "Mix to change. Default both.")},
                    {QStringLiteral("app"), prop("string", "Application name when source is application.")},
                    {QStringLiteral("node"), prop("string", "Optional application stream node.")}},
                   {QStringLiteral("source"), QStringLiteral("enabled")}));
        add(&l, "get_microphone_settings", "Microphone selection, mute, gain, gate, compressor, noise suppression and monitoring for both mixes.",
            Permission::ReadOnly, false,
            schema({{QStringLiteral("profile"), enumeration({"recording", "streaming"}, "Optional profile filter.")}}));
        add(&l, "set_microphone_settings", "Change microphone and processing settings for recording, streaming or both.",
            Permission::Controlled, false,
            schema({{QStringLiteral("profile"), enumeration({"recording", "streaming", "both"}, "Mix to change. Default both.")},
                    {QStringLiteral("device"), prop("string", "Microphone node name or label.")},
                    {QStringLiteral("mic_node"), prop("string", "Alias for device.")},
                    {QStringLiteral("enabled"), prop("boolean", "Enable the microphone.")},
                    {QStringLiteral("muted"), prop("boolean", "Mute the microphone.")},
                    {QStringLiteral("volume"), prop("number", "Microphone volume 0.0-2.0.")},
                    {QStringLiteral("monitor"), prop("boolean", "Enable input monitoring.")},
                    {QStringLiteral("monitor_volume"), prop("number", "Monitoring volume 0.0-2.0.")},
                    {QStringLiteral("gain_db"), prop("number", "Input gain in dB, -24 to 24.")},
                    {QStringLiteral("noise_suppression"), prop("boolean", "Enable built-in noise reduction.")},
                    {QStringLiteral("noise_gate_enabled"), prop("boolean", "Enable the noise gate.")},
                    {QStringLiteral("noise_gate_threshold_db"), prop("number", "Gate threshold -80 to 0 dB.")},
                    {QStringLiteral("compressor_enabled"), prop("boolean", "Enable the compressor.")},
                    {QStringLiteral("compressor_threshold_db"), prop("number", "Compressor threshold -60 to 0 dB.")},
                    {QStringLiteral("compressor_ratio"), prop("number", "Compressor ratio 1-20.")},
                    {QStringLiteral("channel"), enumeration({"stereo", "mono", "left", "right"}, "Channel selection.")}}));
        add(&l, "set_microphone_mute", "Mute or unmute the microphone for recording, streaming or both.",
            Permission::Controlled, false,
            schema({{QStringLiteral("profile"), enumeration({"recording", "streaming", "both"}, "Mix to change. Default both.")},
                    {QStringLiteral("muted"), prop("boolean", "True mutes, false unmutes.")},
                    {QStringLiteral("mute"), prop("boolean", "Alias for muted.")}},
                   {}));
        add(&l, "set_microphone_gain", "Set microphone input gain in dB for recording, streaming or both.",
            Permission::Controlled, false,
            schema({{QStringLiteral("profile"), enumeration({"recording", "streaming", "both"}, "Mix to change. Default both.")},
                    {QStringLiteral("gain_db"), prop("number", "Input gain in dB, -24 to 24.")}},
                   {QStringLiteral("gain_db")}));
        add(&l, "get_audio_tracks", "Recording tracks with names, enable, mute, volume, sources and codec layout.",
            Permission::ReadOnly, false, none);
        add(&l, "set_audio_tracks", "Replace recording track definitions and optional track count.",
            Permission::Controlled, false,
            schema({{QStringLiteral("track_count"), prop("integer", "Number of tracks, 1-4.")},
                    {QStringLiteral("tracks"), prop("array", "Track definitions: [{name,enabled,volume,muted,desktop,mic,apps,app_names}, ...].")}}));
        add(&l, "create_audio_track", "Create an empty recording track and return its index.",
            Permission::Controlled, false,
            schema({{QStringLiteral("name"), prop("string", "Optional track name.")}}));
        add(&l, "delete_audio_track", "Delete a recording track. At least one track must remain.",
            Permission::Controlled, false,
            schema({{QStringLiteral("index"), prop("integer", "Zero-based track index.")}}, {QStringLiteral("index")}));
        add(&l, "assign_audio_source_to_track", "Assign desktop, mic, apps or a named application to a recording track, or remove it.",
            Permission::Controlled, false,
            schema({{QStringLiteral("index"), prop("integer", "Zero-based track index.")},
                    {QStringLiteral("source"), prop("string", "desktop, mic, apps, application, or app:<name>.")},
                    {QStringLiteral("app"), prop("string", "Application name or app id when source is application.")},
                    {QStringLiteral("enabled"), prop("boolean", "True assigns, false removes. Default true.")}},
                   {QStringLiteral("index"), QStringLiteral("source")}));
        add(&l, "get_audio_levels", "Live microphone, desktop, application and track levels.", Permission::ReadOnly, false, none);
        add(&l, "get_audio_routing", "Complete effective routing for both mixes, including per-application decisions.", Permission::ReadOnly, false, none);
        add(&l, "get_audio_diagnostics", "Diagnose missing devices, app routing, channel capture and PipeWire status.",
            Permission::ReadOnly, false,
            schema({{QStringLiteral("app"), prop("string", "Optional application to inspect.")}}));

        add(&l, "get_video_settings", "Recording, streaming and VR video settings with capability flags.",
            Permission::ReadOnly, false,
            schema({{QStringLiteral("profile"), enumeration({"recording", "streaming", "vr"}, "Optional profile filter.")}}));
        add(&l, "set_video_settings", "Change video settings for recording, streaming or VR. Rejects unsupported values.",
            Permission::Controlled, false,
            schema(merge(videoProps(), {{QStringLiteral("profile"), enumeration({"recording", "streaming", "vr"}, "Profile to change.")}}),
                   {QStringLiteral("profile")}));
        add(&l, "list_video_presets", "Built-in and user video presets with the values they apply.", Permission::ReadOnly, false, none);
        add(&l, "set_video_preset", "Apply a video preset to recording, streaming or VR.",
            Permission::Controlled, false,
            schema({{QStringLiteral("profile"), enumeration({"recording", "streaming", "vr"}, "Profile to change.")},
                    {QStringLiteral("preset"), prop("string", "Preset id or name, e.g. balanced, 4k60, Small Files.")}},
                   {QStringLiteral("profile"), QStringLiteral("preset")}));
        add(&l, "create_video_preset", "Save a new video preset. Built-in presets are never changed.",
            Permission::Controlled, false,
            schema(merge({{QStringLiteral("name"), prop("string", "New preset name.")},
                          {QStringLiteral("based_on"), prop("string", "Optional preset id or name to copy.")},
                          {QStringLiteral("copy_current"), prop("boolean", "Start from the current recording video. Default true when based_on is empty.")}},
                         videoProps()),
                   {QStringLiteral("name")}));
        add(&l, "update_video_preset", "Change a user video preset. Built-in presets cannot be changed.",
            Permission::Controlled, false,
            schema(merge({{QStringLiteral("id"), prop("string", "Preset id or current name.")},
                          {QStringLiteral("name"), prop("string", "New preset name.")}},
                         videoProps()),
                   {QStringLiteral("id")}));
        add(&l, "delete_video_preset", "Delete a user video preset. Built-in presets cannot be deleted.",
            Permission::Controlled, false,
            schema({{QStringLiteral("id"), prop("string", "Preset id or name.")}}, {QStringLiteral("id")}));

        add(&l, "get_vr_status", "VR runtime, mirror source and VR profile.", Permission::ReadOnly, false, none);
        add(&l, "list_vr_sources", "Known VR mirror source and runtime processes.", Permission::ReadOnly, false, none);
        add(&l, "set_vr_source", "Select the VR mirror source or enable mirror mode.",
            Permission::Controlled, false,
            schema({{QStringLiteral("kind"), enumeration({"vr", "desktop", "window"}, "Capture kind.")},
                    {QStringLiteral("label"), prop("string", "Display label.")},
                    {QStringLiteral("node"), prop("string", "PipeWire node for a custom source.")},
                    {QStringLiteral("token"), prop("string", "Optional portal restore token.")}}));
        add(&l, "get_vr_settings", "VR profile and mirror settings.", Permission::ReadOnly, false, none);
        add(&l, "set_vr_settings", "Change VR enable, auto-switch, mirror-while-streaming and VR video.",
            Permission::Controlled, false,
            schema(merge(videoProps(), {{QStringLiteral("enabled"), prop("boolean", "Enable the VR profile.")},
                                        {QStringLiteral("auto_switch"), prop("boolean", "Use the VR profile while a runtime runs.")},
                                        {QStringLiteral("profile_name"), prop("string", "Display name for the VR profile.")},
                                        {QStringLiteral("record_mirror_while_streaming"), prop("boolean", "Record the mirror while live.")}})));
        add(&l, "get_vr_runtime", "Active OpenXR runtime, available runtimes, OpenVR compatibility layer and direct capture status.", Permission::ReadOnly, false, none);
        add(&l, "get_vr_session", "Headset connection, VR session state, active application and mirror window status.", Permission::ReadOnly, false, none);
        add(&l, "get_vr_application", "Active VR application, process information, running applications and windows.", Permission::ReadOnly, false, none);
        add(&l, "get_wivrn_status", "WiVRn installation, service, headset, session, refresh rates, codecs and diagnostics.", Permission::ReadOnly, false, none);
        add(&l, "get_headset_status", "Headset connection state and reported headset name.", Permission::ReadOnly, false, none);
        add(&l, "get_vr_capture_source", "Selected VR capture source, availability and upscaling assessment.", Permission::ReadOnly, false, none);
        add(&l, "set_vr_capture_source", "Select a VR mirror window, display, test pattern or configured source. Direct OpenXR and stereo are unsupported.",
            Permission::Controlled, false,
            schema({{QStringLiteral("kind"), enumeration({"mirror", "vr_mirror", "window", "monitor", "desktop", "pipewire_node", "test", "test_pattern", "direct", "stereo"}, "Capture source kind.")},
                    {QStringLiteral("id"), prop("string", "Source id from list_vr_sources.")},
                    {QStringLiteral("window_id"), prop("string", "Window id from list_vr_sources.")},
                    {QStringLiteral("label"), prop("string", "Display label for the source.")},
                    {QStringLiteral("node"), prop("string", "PipeWire node for kind=pipewire_node.")}}));
        add(&l, "get_vr_capture_settings", "VR video settings, source assessment, upscaling warnings and capture state.", Permission::ReadOnly, false, none);
        add(&l, "set_vr_capture_settings", "Change VR video settings, capture mode, stop-on-session-end and auto-recovery. Validates the source before applying.",
            Permission::Controlled, false,
            schema(merge(videoProps(), {{QStringLiteral("capture_mode"), enumeration({"mirror", "direct", "stereo"}, "Capture mode. Only mirror is supported.")},
                                        {QStringLiteral("stop_on_session_end"), prop("boolean", "Stop VR outputs on headset disconnect, session end or game exit.")},
                                        {QStringLiteral("auto_recover_capture"), prop("boolean", "Reopen capture when the mirror window reappears.")}})));
        add(&l, "start_vr_capture", "Start VR capture preview. Set start_recording or start_streaming to start outputs too.",
            Permission::Controlled, false,
            schema({{QStringLiteral("start_recording"), prop("boolean", "Start VR recording after capture starts.")},
                    {QStringLiteral("start_streaming"), prop("boolean", "Start VR streaming after capture starts.")}}));
        add(&l, "stop_vr_capture", "Stop VR capture preview. Use stop_recording or stop_streaming to stop active outputs.",
            Permission::Controlled, false,
            schema({{QStringLiteral("stop_recording"), prop("boolean", "Stop VR recording.")},
                    {QStringLiteral("stop_streaming"), prop("boolean", "Stop VR streaming.")}}));
        add(&l, "get_vr_capture_status", "VR capture state, source, output FPS and recovery status.", Permission::ReadOnly, false, none);
        add(&l, "refresh_vr_sources", "Refresh VR runtime, application, mirror window and display sources.", Permission::ReadOnly, false, none);
        add(&l, "list_vr_profiles", "Built-in and user VR profiles with the active profile.", Permission::ReadOnly, false, none);
        add(&l, "get_vr_profile", "Read one VR profile and its video settings.",
            Permission::ReadOnly, false,
            schema({{QStringLiteral("id"), prop("string", "VR profile id or name.")}}, {QStringLiteral("id")}));
        add(&l, "create_vr_profile", "Create a user VR profile with optional video overrides and per-game application match.",
            Permission::Controlled, false,
            schema(merge(videoProps(), {{QStringLiteral("name"), prop("string", "New profile name.")},
                                        {QStringLiteral("application"), prop("string", "Optional game/process/exe name to match automatically.")},
                                        {QStringLiteral("capture_mode"), enumeration({"mirror", "direct", "stereo"}, "Capture mode. Only mirror is supported.")},
                                        {QStringLiteral("source_kind"), enumeration({"vr_mirror", "desktop", "test_pattern"}, "Optional capture source kind.")},
                                        {QStringLiteral("source_label"), prop("string", "Optional capture source label.")}}),
                   {QStringLiteral("name")}));
        add(&l, "update_vr_profile", "Update a user VR profile.",
            Permission::Controlled, false,
            schema(merge(videoProps(), {{QStringLiteral("id"), prop("string", "User VR profile id or name.")},
                                        {QStringLiteral("name"), prop("string", "New profile name.")},
                                        {QStringLiteral("application"), prop("string", "Game/process/exe name to match; empty clears it.")},
                                        {QStringLiteral("capture_mode"), enumeration({"mirror", "direct", "stereo"}, "Capture mode. Only mirror is supported.")},
                                        {QStringLiteral("source_kind"), enumeration({"vr_mirror", "desktop", "test_pattern"}, "Optional capture source kind.")},
                                        {QStringLiteral("source_label"), prop("string", "Optional capture source label.")}}),
                   {QStringLiteral("id")}));
        add(&l, "delete_vr_profile", "Delete a user VR profile. Built-in profiles cannot be deleted.",
            Permission::Controlled, false,
            schema({{QStringLiteral("id"), prop("string", "User VR profile id or name.")}}, {QStringLiteral("id")}));
        add(&l, "activate_vr_profile", "Activate a built-in or user VR profile.",
            Permission::Controlled, false,
            schema({{QStringLiteral("id"), prop("string", "VR profile id or name.")}}, {QStringLiteral("id")}));
        add(&l, "list_vr_audio_devices", "VR game audio, WiVRn virtual speaker, headset microphone and desktop audio devices with routing.", Permission::ReadOnly, false, none);
        add(&l, "get_vr_audio_settings", "VR audio routing flags, effective recording/streaming mixes and devices.", Permission::ReadOnly, false, none);
        add(&l, "set_vr_audio_settings", "Change VR audio include/exclude flags and routing for recording and streaming independently.",
            Permission::Controlled, false,
            schema({{QStringLiteral("game_audio_recording"), prop("boolean", "Include VR game audio in recording.")},
                    {QStringLiteral("game_audio_streaming"), prop("boolean", "Include VR game audio in streaming.")},
                    {QStringLiteral("headset_mic_recording"), prop("boolean", "Include headset microphone in recording.")},
                    {QStringLiteral("headset_mic_streaming"), prop("boolean", "Include headset microphone in streaming.")},
                    {QStringLiteral("virtual_speaker_recording"), prop("boolean", "Use WiVRn virtual speaker output in recording.")},
                    {QStringLiteral("virtual_speaker_streaming"), prop("boolean", "Use WiVRn virtual speaker output in streaming.")},
                    {QStringLiteral("include_recording"), prop("array", "Application names to include in recording.")},
                    {QStringLiteral("exclude_recording"), prop("array", "Application names to exclude from recording.")},
                    {QStringLiteral("include_streaming"), prop("array", "Application names to include in streaming.")},
                    {QStringLiteral("exclude_streaming"), prop("array", "Application names to exclude from streaming.")},
                    {QStringLiteral("recording_mic_node"), prop("string", "Recording microphone node name or empty to clear.")},
                    {QStringLiteral("streaming_mic_node"), prop("string", "Streaming microphone node name or empty to clear.")},
                    {QStringLiteral("recording_desktop_sink"), prop("string", "Recording desktop sink node name or empty to clear.")},
                    {QStringLiteral("streaming_desktop_sink"), prop("string", "Streaming desktop sink node name or empty to clear.")}}));
        add(&l, "get_vr_diagnostics", "VR checks, issues, capture modes and component diagnostics.", Permission::ReadOnly, false, none);
        add(&l, "get_openxr_status", "Active OpenXR runtime, loader, runtimes, OpenVR compatibility and direct capture status.", Permission::ReadOnly, false, none);
        add(&l, "get_wivrn_diagnostics", "WiVRn installation, D-Bus, service, logs and configuration safety state.", Permission::ReadOnly, false, none);
        add(&l, "get_vr_performance", "VR application FPS, capture FPS, recording/streaming FPS, dropped frames, encoder lag and GPU/CPU usage.", Permission::ReadOnly, false, none);

        add(&l, "list_sources", "Source scenes and the active scene.", Permission::ReadOnly, false, none);
        add(&l, "add_source", "Add a named source scene.",
            Permission::Controlled, false,
            schema({{QStringLiteral("name"), prop("string", "Scene name.")},
                    {QStringLiteral("kind"), enumeration({"desktop", "window", "pipewire", "vr", "test"}, "Capture kind.")},
                    {QStringLiteral("node"), prop("string", "PipeWire node for kind=pipewire.")},
                    {QStringLiteral("label"), prop("string", "Optional label.")},
                    {QStringLiteral("token"), prop("string", "Optional portal restore token.")}},
                   {QStringLiteral("name"), QStringLiteral("kind")}));
        add(&l, "remove_source", "Remove a source scene that is not active.",
            Permission::Controlled, false,
            schema({{QStringLiteral("name"), prop("string", "Scene name.")}}, {QStringLiteral("name")}));
        add(&l, "update_source", "Change a source scene.",
            Permission::Controlled, false,
            schema({{QStringLiteral("name"), prop("string", "Existing scene name.")},
                    {QStringLiteral("new_name"), prop("string", "New name.")},
                    {QStringLiteral("kind"), enumeration({"desktop", "window", "pipewire", "vr", "test"}, "New kind.")},
                    {QStringLiteral("node"), prop("string", "New PipeWire node.")},
                    {QStringLiteral("label"), prop("string", "New label.")},
                    {QStringLiteral("token"), prop("string", "New portal restore token.")}},
                   {QStringLiteral("name")}));
        add(&l, "set_source_enabled", "Enable or disable a source scene.",
            Permission::Controlled, false,
            schema({{QStringLiteral("name"), prop("string", "Scene name.")},
                    {QStringLiteral("enabled"), prop("boolean", "Enabled state.")}},
                   {QStringLiteral("name"), QStringLiteral("enabled")}));
        add(&l, "list_scenes", "All scenes and the active scene.", Permission::ReadOnly, false, none);
        add(&l, "set_active_scene", "Switch to a scene. Rejected while recording or streaming.",
            Permission::Controlled, false,
            schema({{QStringLiteral("name"), prop("string", "Scene name.")}}, {QStringLiteral("name")}));

        const QJsonObject profileIdProps{
            {QStringLiteral("id"), prop("string", "Profile id or name.")},
            {QStringLiteral("name"), prop("string", "Profile id or name (legacy alias).")},
            {QStringLiteral("profile"), prop("string", "Profile id or name (legacy alias).")},
            {QStringLiteral("profile_id"), prop("string", "Profile id (legacy alias).")}};
        add(&l, "list_profiles", "Built-in and user unified profiles with type, category, configuration summaries, assignments and last-used date.", Permission::ReadOnly, false, none);
        add(&l, "get_profile", "Profile details with stream keys removed.",
            Permission::ReadOnly, false, schema(profileIdProps));
        add(&l, "create_profile", "Create a user profile. Without a base it captures the current recording/streaming/VR settings.",
            Permission::Controlled, false,
            schema({{QStringLiteral("name"), prop("string", "New profile name.")},
                    {QStringLiteral("type"), enumeration({"combined", "recording", "streaming", "vr"}, "Profile type. Default combined.")},
                    {QStringLiteral("category"), prop("string", "Optional category for organizing profiles.")},
                    {QStringLiteral("note"), prop("string", "Short note or description.")},
                    {QStringLiteral("description"), prop("string", "Alias for note.")},
                    {QStringLiteral("base_profile"), prop("string", "Optional existing profile id/name to copy instead of the current settings.")}},
                   {QStringLiteral("name")}));
        add(&l, "update_profile", "Update a user profile metadata and optionally recapture its settings from the current configuration.",
            Permission::Controlled, false,
            schema(merge(profileIdProps, {{QStringLiteral("new_name"), prop("string", "Rename the profile.")},
                                          {QStringLiteral("type"), enumeration({"combined", "recording", "streaming", "vr"}, "Profile type.")},
                                          {QStringLiteral("category"), prop("string", "Category.")},
                                          {QStringLiteral("note"), prop("string", "Note.")},
                                          {QStringLiteral("description"), prop("string", "Alias for note.")},
                                          {QStringLiteral("from_current"), prop("boolean", "Recapture settings from the current configuration.")}})));
        add(&l, "duplicate_profile", "Duplicate a built-in or user profile as a new user profile.",
            Permission::Controlled, false,
            schema(merge(profileIdProps, {{QStringLiteral("new_name"), prop("string", "Name for the duplicate.")}}),
                   {QStringLiteral("new_name")}));
        add(&l, "set_default_profile", "Set the default unified profile used when no game profile is active or as a restore fallback.",
            Permission::Controlled, false, schema(profileIdProps));
        add(&l, "delete_profile", "Delete a user profile. Needs full permission and confirm=true.",
            Permission::Full, true,
            schema(merge(profileIdProps, {{QStringLiteral("confirm"), prop("boolean", "Must be true after the user agrees.")}})));
        add(&l, "activate_profile", "Apply a profile. Rejected with an explanation if active recording/streaming prevents it.",
            Permission::Controlled, false, schema(profileIdProps));
        add(&l, "export_profile", "Return a portable profile JSON (nebula-profile) and a redacted settings snapshot. Stream keys are never included.",
            Permission::ReadOnly, false, schema(profileIdProps));
        add(&l, "import_profile", "Import a validated profile JSON. Legacy AppSettings exports and nebula-profile objects are accepted; stream keys and unrelated paths are rejected/stripped.",
            Permission::Full, true,
            schema({{QStringLiteral("name"), prop("string", "Optional profile name override (legacy imports require it).")},
                    {QStringLiteral("description"), prop("string", "Description for legacy imports.")},
                    {QStringLiteral("profile"), prop("object", "nebula-profile JSON, wrapper from export_profile, or legacy AppSettings object.")},
                    {QStringLiteral("profile_json"), prop("string", "Profile JSON as a string.")},
                    {QStringLiteral("overwrite"), prop("boolean", "Replace an existing user profile with the same name/id.")},
                    {QStringLiteral("confirm"), prop("boolean", "Confirm replacing an existing profile.")}}));
        add(&l, "assign_profile_to_application", "Associate a profile with an application/game using a configurable matching rule.",
            Permission::Controlled, false,
            schema({{QStringLiteral("profile_id"), prop("string", "Profile id or name.")},
                    {QStringLiteral("profile"), prop("string", "Alias for profile_id.")},
                    {QStringLiteral("application"), prop("string", "Display application name; also the default pattern.")},
                    {QStringLiteral("pattern"), prop("string", "Match pattern; defaults to application.")},
                    {QStringLiteral("match_type"), enumeration({"name", "process", "exe", "app_id", "regex"}, "Matching rule. Default name.")},
                    {QStringLiteral("auto_start_recording"), prop("boolean", "Explicitly start recording on launch. Default false.")},
                    {QStringLiteral("auto_start_streaming"), prop("boolean", "Explicitly start streaming on launch. Default false.")},
                    {QStringLiteral("priority"), prop("integer", "Higher priority wins when rules overlap.")}},
                   {QStringLiteral("application")}));
        add(&l, "remove_profile_assignment", "Remove a game/application profile assignment by assignment id.",
            Permission::Controlled, false,
            schema({{QStringLiteral("id"), prop("string", "Assignment id from profiles://assignments or get_auto_profile_switching.")}},
                   {QStringLiteral("id")}));
        add(&l, "get_active_profile", "Currently active unified profile, including the active application and default profile.", Permission::ReadOnly, false, none);
        add(&l, "list_running_applications", "Detected running user applications and games (includes VR and PipeWire audio sources).", Permission::ReadOnly, false, none);
        add(&l, "list_detected_games", "Running applications classified as games or VR applications.", Permission::ReadOnly, false, none);
        add(&l, "get_game_profile", "Profile assigned to an application/game and the matching rule.",
            Permission::ReadOnly, false,
            schema({{QStringLiteral("application"), prop("string", "Application/game name, exe or app id.")}}, {QStringLiteral("application")}));
        add(&l, "set_game_profile", "Assign a profile to an application/game (by name).",
            Permission::Controlled, false,
            schema({{QStringLiteral("application"), prop("string", "Application/game name.")},
                    {QStringLiteral("profile_id"), prop("string", "Profile id or name.")},
                    {QStringLiteral("profile"), prop("string", "Alias for profile_id.")},
                    {QStringLiteral("match_type"), enumeration({"name", "process", "exe", "app_id", "regex"}, "Matching rule. Default name.")},
                    {QStringLiteral("pattern"), prop("string", "Optional pattern.")}},
                   {QStringLiteral("application")}));
        add(&l, "get_auto_profile_switching", "Whether automatic game profile switching is enabled and the current detection state.", Permission::ReadOnly, false, none);
        add(&l, "set_auto_profile_switching", "Enable or disable automatic profile switching on game launch/close.",
            Permission::Controlled, false,
            schema({{QStringLiteral("enabled"), prop("boolean", "Enable automatic switching.")}}, {QStringLiteral("enabled")}));

        add(&l, "get_performance_status", "Live CPU, memory, GPU/VRAM, encoder, capture, audio, disk, network and VR performance metrics.", Permission::ReadOnly, false, none);
        add(&l, "get_hardware_capabilities", "Detected GPU vendor/model, encoders, codecs, presets, formats, resolutions, FPS, session limit notes, CPU and memory.", Permission::ReadOnly, false, none);
        add(&l, "get_gpu_statistics", "Current GPU utilization, encoder load, VRAM and temperature with source and availability.", Permission::ReadOnly, false, none);
        add(&l, "get_cpu_statistics", "Current CPU usage and CPU model/cores/flags.", Permission::ReadOnly, false, none);
        add(&l, "get_memory_statistics", "Current system memory usage and totals.", Permission::ReadOnly, false, none);
        add(&l, "get_recording_performance", "Recording FPS, dropped frames, encoder lag, encode/write times, bitrate and disk write speed.", Permission::ReadOnly, false, none);
        add(&l, "get_streaming_performance", "Streaming FPS, dropped frames, encoder lag, network stability, upload and target bitrate.", Permission::ReadOnly, false, none);
        add(&l, "get_performance_recommendations", "Actionable recommendations for encoder, GPU, memory, CPU, disk, network, capture, audio and VR problems.", Permission::ReadOnly, false, none);
        add(&l, "analyze_performance", "Full performance analysis with recommendations, output feasibility, encoder comparison and optimization history. Performs no changes.", Permission::ReadOnly, false, none);
        add(&l, "get_optimization_settings", "Automatic optimization settings, safe scope and recent history.", Permission::ReadOnly, false, none);
        add(&l, "set_optimization_settings", "Change optional safe automatic optimization settings. Game and VR runtime settings are never touched.",
            Permission::Controlled, false,
            schema({{QStringLiteral("automatic"), prop("boolean", "Enable automatic safe optimization.")},
                    {QStringLiteral("enabled"), prop("boolean", "Alias for automatic.")},
                    {QStringLiteral("allow_bitrate_reduction"), prop("boolean", "Allow bitrate reduction.")},
                    {QStringLiteral("allow_fps_reduction"), prop("boolean", "Allow recording FPS reduction at next start.")},
                    {QStringLiteral("allow_resolution_reduction"), prop("boolean", "Allow recording resolution reduction at next start.")},
                    {QStringLiteral("cooldown_seconds"), prop("integer", "Minimum seconds between automatic changes, 5-600.")}}));
        const QJsonObject benchProps{
            {QStringLiteral("seconds"), prop("number", "Test duration, 0.5-15 seconds. Default 2.")},
            {QStringLiteral("width"), prop("integer", "Test width.")},
            {QStringLiteral("height"), prop("integer", "Test height.")},
            {QStringLiteral("fps"), prop("integer", "Test FPS.")},
            {QStringLiteral("codec"), enumeration({"h264", "hevc"}, "Video codec.")},
            {QStringLiteral("encoder"), enumeration({"auto", "hardware", "software"}, "Encoder preference.")},
            {QStringLiteral("bitrate_mode"), enumeration({"quality", "cbr", "vbr"}, "Rate control.")},
            {QStringLiteral("bitrate_kbps"), prop("integer", "Bitrate target.")},
            {QStringLiteral("quality"), enumeration({"small", "balanced", "high", "maximum"}, "Quality preset.")},
            {QStringLiteral("label"), prop("string", "Optional result label.")}};
        add(&l, "run_encoder_benchmark", "Initialize and run the real encoder on a controlled test pattern; stores the report.",
            Permission::Controlled, false, schema(benchProps));
        add(&l, "run_capture_benchmark", "Measure real test-pattern capture FPS and drops; stores the report.",
            Permission::Controlled, false, schema(benchProps));
        add(&l, "run_output_benchmark", "Record the test pattern through the real encoder, muxer and disk write path; stores the report.",
            Permission::Controlled, false, schema(benchProps));
        add(&l, "run_simultaneous_benchmark", "Record and stream simultaneously to a localhost-only RTMP test endpoint. Public stream servers are rejected.",
            Permission::Controlled, false,
            schema(merge(benchProps, {{QStringLiteral("stream_url"), prop("string", "rtmp://127.0.0.1:port/live local test endpoint.")},
                                      {QStringLiteral("stream_key"), prop("string", "Optional local test stream key.")},
                                      {QStringLiteral("stream_width"), prop("integer", "Stream width.")},
                                      {QStringLiteral("stream_height"), prop("integer", "Stream height.")},
                                      {QStringLiteral("stream_fps"), prop("integer", "Stream FPS.")},
                                      {QStringLiteral("stream_bitrate_kbps"), prop("integer", "Stream bitrate.")}}),
                   {QStringLiteral("stream_url")}));
        add(&l, "get_benchmark_results", "Stored benchmark reports and comparison of the latest two runs.", Permission::ReadOnly, false, none);

        add(&l, "get_application_diagnostics", "Application state, process/runtime information, component status and recent errors.", Permission::ReadOnly, false, none);
        add(&l, "get_component_status", "Status of capture, encoder, audio, recording, streaming, VR, overlay, monitor and MCP components.", Permission::ReadOnly, false, none);
        add(&l, "get_dependency_status", "Detected external runtime/library/PipeWire/FFmpeg/portal/tool dependencies and what was not detected.", Permission::ReadOnly, false, none);
        add(&l, "get_runtime_information", "Process, Qt, OS/kernel, platform, memory, paths and uptime information.", Permission::ReadOnly, false, none);
        add(&l, "reset_settings_section", "Reset one settings section to safe defaults. Credentials are kept separate.",
            Permission::Controlled, false,
            schema({{QStringLiteral("section"), enumeration({"recording", "recording_video", "recording_audio", "streaming", "streaming_video", "streaming_audio", "audio", "vr", "overlay", "optimization", "general", "profiles"}, "Settings section to reset.")}},
                   {QStringLiteral("section")}));
        add(&l, "reset_all_settings", "Reset all settings to safe defaults. Needs full permission and confirm=true. Streaming destinations and keys are kept separate.",
            Permission::Full, true,
            schema({{QStringLiteral("confirm"), prop("boolean", "Must be true after the user agrees.")}},
                   {QStringLiteral("confirm")}));

        add(&l, "get_mcp_status", "MCP permissions, client, tool count and action log.", Permission::ReadOnly, false, none);

        add(&l, "show_overlay", "Open the gaming overlay on the running desktop app.",
            Permission::Controlled, false, none);
        add(&l, "hide_overlay", "Close the gaming overlay and return focus to the previous app.",
            Permission::Controlled, false, none);
        add(&l, "toggle_overlay", "Open the overlay if it is hidden, or close it if visible.",
            Permission::Controlled, false, none);
        add(&l, "get_overlay_status", "Overlay visibility, backend, monitor and capture-exclusion state.",
            Permission::ReadOnly, false, none);
        add(&l, "get_overlay_settings", "Overlay enable state, hotkeys, monitor, dimming and capture exclusion.",
            Permission::ReadOnly, false, none);
        add(&l, "set_overlay_settings", "Change overlay enable state, dimming, monitor, scale, element visibility or capture exclusion.",
            Permission::Controlled, false,
            schema({{QStringLiteral("enabled"), prop("boolean", "Enable or disable the overlay.")},
                    {QStringLiteral("dim_opacity"), prop("integer", "Background dimming, 20-100 percent.")},
                    {QStringLiteral("hide_from_capture"), prop("boolean", "Add or remove the KWin capture-exclusion rule.")},
                    {QStringLiteral("monitor_index"), prop("integer", "Screen index, or -1 for the primary display.")},
                    {QStringLiteral("remember_monitor"), prop("boolean", "Keep using the selected screen.")},
                    {QStringLiteral("overlay_scale"), prop("integer", "Overlay scale percent, 80-125.")},
                    {QStringLiteral("show_replay"), prop("boolean", "Show replay status element (replay feature is not implemented).")},
                    {QStringLiteral("show_recording"), prop("boolean", "Show recording status element.")},
                    {QStringLiteral("show_streaming"), prop("boolean", "Show streaming status element.")},
                    {QStringLiteral("show_vr"), prop("boolean", "Show VR status element.")},
                    {QStringLiteral("show_performance"), prop("boolean", "Show performance indicators.")},
                    {QStringLiteral("show_quick_actions"), prop("boolean", "Show quick actions.")},
                    {QStringLiteral("show_profile_selector"), prop("boolean", "Show quick profile selector.")},
                    {QStringLiteral("show_screenshot"), prop("boolean", "Show screenshot button.")},
                    {QStringLiteral("toggle_overlay"), prop("string", "Global overlay hotkey, e.g. Meta+Shift+Z.")},
                    {QStringLiteral("toggle_recording"), prop("string", "Global recording hotkey.")},
                    {QStringLiteral("toggle_streaming"), prop("string", "Global streaming hotkey.")},
                    {QStringLiteral("screenshot"), prop("string", "Global screenshot hotkey.")}}));
        add(&l, "get_global_shortcuts", "Overlay and recording hotkeys with their backend.",
            Permission::ReadOnly, false, none);
        add(&l, "set_global_shortcut", "Change one global hotkey. Conflicts are rejected.",
            Permission::Controlled, false,
            schema({{QStringLiteral("id"), enumeration({"toggle_overlay", "toggle_recording", "screenshot", "toggle_replay"}, "Shortcut to change.")},
                    {QStringLiteral("sequence"), prop("string", "Key combination in portable text, e.g. Meta+Shift+Z. Empty clears it.")}},
                   {QStringLiteral("id"), QStringLiteral("sequence")}));
        add(&l, "reset_global_shortcut", "Restore one global hotkey to its built-in default.",
            Permission::Controlled, false,
            schema({{QStringLiteral("id"), enumeration({"toggle_overlay", "toggle_recording", "screenshot", "toggle_replay"}, "Shortcut to reset.")}},
                   {QStringLiteral("id")}));
        add(&l, "get_overlay_monitor", "Current overlay monitor and the available screens.",
            Permission::ReadOnly, false, none);
        add(&l, "set_overlay_monitor", "Choose the overlay monitor, or -1 for the primary display.",
            Permission::Controlled, false,
            schema({{QStringLiteral("index"), prop("integer", "Screen index, or -1 for the primary display.")}},
                   {QStringLiteral("index")}));
        add(&l, "list_displays", "List connected displays with connector, EDID data, resolution, refresh rate, position and selection state.",
            Permission::ReadOnly, false, none);
        add(&l, "get_overlay_display", "The display selected for the overlay, including whether it is connected.",
            Permission::ReadOnly, false, none);
        add(&l, "set_overlay_display", "Select the display that the overlay opens on. Use an id from list_displays, or primary.",
            Permission::Controlled, false,
            schema({{QStringLiteral("id"), prop("string", "Display id from list_displays, or primary.")}},
                   {QStringLiteral("id")}));
        add(&l, "get_display_information", "Detailed information for one display, or every display when id is omitted.",
            Permission::ReadOnly, false,
            schema({{QStringLiteral("id"), prop("string", "Display id, or omit for every display.")}}));
        add(&l, "get_display_status", "Selected display availability, connected display count and the screen the overlay is showing on.",
            Permission::ReadOnly, false, none);
        add(&l, "test_overlay_display", "Open the overlay in test mode on the selected display. It does not start recording or streaming.",
            Permission::Controlled, false,
            schema({{QStringLiteral("id"), prop("string", "Optional display id to test without changing the saved selection.")}}));
        add(&l, "refresh_displays", "Rescan connected displays and return the current list.",
            Permission::ReadOnly, false, none);

        // Output schemas for the main structured responses. Each schema is
        // intentionally tied to keys the handlers always return; tests call
        // Control::validateSchema against real responses.
        auto out = [&l](const char *name, std::initializer_list<const char *> required) {
            for (Control::Tool &t : l) {
                if (t.name != QLatin1String(name))
                    continue;
                QJsonObject props;
                QJsonArray req;
                for (const char *key : required) {
                    const QString k = QString::fromLatin1(key);
                    props.insert(k, QJsonObject());
                    req.append(k);
                }
                t.outputSchema = QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                                             {QStringLiteral("properties"), props},
                                             {QStringLiteral("required"), req}};
            }
        };
        out("get_app_status", {"app", "version", "recording", "streaming", "busy", "permissions", "capture", "recording_status", "stream_status"});
        out("get_recording_status", {"active", "paused", "recording", "state", "kbps", "fps", "encoder", "path"});
        out("get_recording_settings", {"destination", "video", "container"});
        out("get_recording_directory", {"directory", "free_bytes"});
        out("get_stream_status", {"live", "state", "destination_id", "key_configured", "fps", "encoder"});
        out("get_stream_settings", {"provider", "key_configured", "video", "audio"});
        out("get_stream_destination", {"id", "name", "provider", "server_url"});
        out("list_stream_destinations", {"destinations", "active_destination_id"});
        out("get_audio_status", {"channel_count", "microphones", "outputs"});
        out("get_audio_settings", {"recording", "streaming"});
        out("get_streaming_audio_mix", {"mode", "quality", "mic", "desktop", "apps"});
        out("get_recording_audio_mix", {"mode", "quality", "mic", "desktop", "apps"});
        for (Control::Tool &t : l) {
            if (t.name != QLatin1String("get_video_settings"))
                continue;
            QJsonObject props;
            for (const char *key : {"recording", "streaming", "vr", "caps_ready", "engine"})
                props.insert(QString::fromLatin1(key), QJsonObject());
            t.outputSchema = QJsonObject{{QStringLiteral("type"), QStringLiteral("object")},
                                         {QStringLiteral("properties"), props},
                                         {QStringLiteral("required"), QJsonArray{QStringLiteral("caps_ready"), QStringLiteral("engine")}}};
        }
        out("get_encoder_capabilities", {"caps_ready", "hardware_available", "software_available"});
        out("get_vr_status", {"active", "status", "runtime", "enabled", "capture_mode"});
        out("get_overlay_status", {"available", "visible", "enabled", "backend"});
        out("get_overlay_settings", {"enabled", "monitor_index", "overlay_scale"});
        out("get_active_profile", {"active_profile"});
        out("list_profiles", {"profiles"});
        out("get_performance_status", {"cpu", "memory", "recording", "streaming"});
        out("get_output_status", {"recording", "streaming", "capture"});
        out("get_output_statistics", {"recording", "streaming"});
        out("get_diagnostics", {"version", "caps_ready", "recording", "streaming", "mcp"});
        out("get_mcp_status", {"permissions", "tools", "resources", "prompts"});
        return l;
    }

    static Result invoke(Control *c, const QString &name, const QJsonObject &a)
    {
        AppController *app = c->m_app;
        auto caps = [app]() { return app->caps(); };
        auto settings = [app]() { return app->appSettings(); };
        auto apply = [app](const AppSettings &s) { app->applySettings(s); };
        auto status = [c]() { return c->statusJson(); };
        auto boolArg = [&a](const char *k, bool d = false) {
            return a.value(QLatin1String(k)).toBool(d);
        };
        auto intArg = [&a](const char *k, int d = 0) {
            return a.value(QLatin1String(k)).toInt(d);
        };
        auto strArg = [&a](const char *k) {
            return a.value(QLatin1String(k)).toString();
        };
        auto requireCredentialApproval = [&](const QString &url, const QString &name) -> Result {
            const bool local = isLoopbackRtmpUrl(url);
            const Control::ApprovalResult approval = c->requireSensitiveApproval(
                QStringLiteral("change_stream_credentials"),
                QJsonObject{{QStringLiteral("path"), name},
                            {QStringLiteral("server_url"), StreamSupport::redactServerUrl(url)},
                            {QStringLiteral("local_test"), local}});
            if (!approval.ok)
                return c->fail(approval.code, approval.message);
            return c->ok({});
        };
        auto requireStreamStartApproval = [&]() -> Result {
            const AppSettings st = settings();
            const QString url = StreamSupport::serverUrlFor(st.stream);
            const bool local = isLoopbackRtmpUrl(url);
            const Control::ApprovalResult approval = c->requireSensitiveApproval(
                local ? QStringLiteral("start_streaming") : QStringLiteral("start_public_stream"),
                QJsonObject{{QStringLiteral("path"), StreamSupport::redactServerUrl(url)},
                            {QStringLiteral("host"), QUrl(url).host()},
                            {QStringLiteral("local_test"), local},
                            {QStringLiteral("detail"), local
                                ? QStringLiteral("Start a local test stream to %1?").arg(StreamSupport::redactServerUrl(url))
                                : QStringLiteral("Start a PUBLIC livestream to %1 (%2)? This broadcasts outside this computer.")
                                      .arg(app->streamDestinationName(), StreamSupport::redactServerUrl(url))}});
            if (!approval.ok)
                return c->fail(approval.code, approval.message);
            return c->ok({});
        };

        if (name == QLatin1String("get_app_status"))
            return c->ok(status());
        if (name == QLatin1String("get_system_stats"))
            return c->ok(c->systemJson());
        if (name == QLatin1String("get_capture_status")) {
            QJsonObject o = status().value(QStringLiteral("capture")).toObject();
            o.insert(QStringLiteral("recording"), app->isRecording());
            o.insert(QStringLiteral("streaming"), app->isStreaming());
            o.insert(QStringLiteral("source_settings"), c->sourceJson(settings().recordingSource));
            o.insert(QStringLiteral("portal"), QJsonValue::fromVariant(caps().value(QStringLiteral("portal"))));
            o.insert(QStringLiteral("recovery_count"), app->recoveryCount());
            return c->ok(o);
        }
        if (name == QLatin1String("get_encoder_capabilities")) {
            QJsonObject o = QJsonObject::fromVariantMap(caps());
            o.insert(QStringLiteral("caps_ready"), app->capsReady());
            o.insert(QStringLiteral("engine"), app->engineSummary());
            o.insert(QStringLiteral("hardware_available"),
                     caps().value(QStringLiteral("h264")).toBool()
                         || caps().value(QStringLiteral("hevc")).toBool());
            o.insert(QStringLiteral("software_available"),
                     caps().value(QStringLiteral("x264")).toBool()
                         || caps().value(QStringLiteral("x265")).toBool());
            o.insert(QStringLiteral("limits"),
                     QJsonObject{{QStringLiteral("h264_max_width"), 4096},
                                 {QStringLiteral("hevc_max_width"), 8192},
                                 {QStringLiteral("max_height"), 4320},
                                 {QStringLiteral("max_fps"), 240},
                                 {QStringLiteral("fps_options"), QJsonArray{24, 30, 60, 90, 120}},
                                 {QStringLiteral("resolution_options"),
                                  QJsonArray{QStringLiteral("720p"), QStringLiteral("1080p"),
                                             QStringLiteral("1440p"), QStringLiteral("4K"),
                                             QStringLiteral("custom")}}});
            QJsonArray formats{QStringLiteral("yuv420p")};
            if (caps().value(QStringLiteral("tenbit")).toBool())
                formats.append(QStringLiteral("p010le"));
            o.insert(QStringLiteral("color_formats"), formats);
            o.insert(QStringLiteral("quality_presets"),
                     QJsonArray{QStringLiteral("small"), QStringLiteral("balanced"),
                                QStringLiteral("high"), QStringLiteral("maximum")});
            o.insert(QStringLiteral("rate_control"),
                     QJsonArray{QStringLiteral("quality"), QStringLiteral("cbr"),
                                QStringLiteral("vbr")});
            o.insert(QStringLiteral("scaling"),
                     QJsonArray{QStringLiteral("nearest"), QStringLiteral("bilinear"),
                                QStringLiteral("bicubic"), QStringLiteral("lanczos")});
            const QJsonObject unified = QJsonObject::fromVariantMap(app->encoderCapabilities());
            o.insert(QStringLiteral("gpu_info"), unified.value(QStringLiteral("gpu")));
            for (const QString &key : {QStringLiteral("encoders"), QStringLiteral("codecs"), QStringLiteral("presets"),
                                       QStringLiteral("frame_rates"), QStringLiteral("resolutions"),
                                       QStringLiteral("session_limits"), QStringLiteral("selected_for_h264"),
                                       QStringLiteral("selected_for_hevc"), QStringLiteral("nvenc_h264"),
                                       QStringLiteral("nvenc_hevc"), QStringLiteral("nvenc_hevc_10bit"),
                                       QStringLiteral("nvenc_hevc_4k120"), QStringLiteral("vaapi_probe_h264"),
                                       QStringLiteral("vaapi_probe_hevc"), QStringLiteral("x264"),
                                       QStringLiteral("x265"), QStringLiteral("x265_10bit"),
                                       QStringLiteral("hardware_encoding_available"), QStringLiteral("vaapi_note")}) {
                if (unified.contains(key))
                    o.insert(key, unified.value(key));
            }
            o.insert(QStringLiteral("capture_note"),
                     QStringLiteral("The capture source may be smaller than the output. Nebula scales it and reports the real captured size."));
            return c->ok(o);
        }
        if (name == QLatin1String("get_diagnostics"))
            return c->ok(c->diagnosticsJson());
        if (name == QLatin1String("get_recent_errors"))
            return c->ok(c->errorsJson(intArg("limit", 20)));

        // -------------------------------------------- Phase 5 independent outputs
        if (name == QLatin1String("start_recording_and_streaming")) {
            if (!app->isStreaming()) {
                const AppSettings st = settings();
                const QString url = StreamSupport::serverUrlFor(st.stream);
                if (!url.isEmpty() && !st.stream.streamKey.isEmpty()) {
                    const Result approved = requireStreamStartApproval();
                    if (!approved.ok)
                        return approved;
                }
            }
            const QVariantMap result = app->startRecordingAndStreaming();
            QJsonObject o = QJsonObject::fromVariantMap(result);
            o.insert(QStringLiteral("recording_active"), app->isRecording());
            o.insert(QStringLiteral("streaming_active"), app->isStreaming());
            o.insert(QStringLiteral("stream_state"), app->streamState());
            return c->ok(o);
        }
        if (name == QLatin1String("get_output_status"))
            return c->ok(c->outputStatusJson());
        if (name == QLatin1String("get_output_statistics"))
            return c->ok(c->outputStatisticsJson());
        if (name == QLatin1String("get_resource_usage"))
            return c->ok(c->resourceUsageJson());
        if (name == QLatin1String("get_encoder_status"))
            return c->ok(c->encoderStatusJson());
        if (name == QLatin1String("get_recording_errors"))
            return c->ok(c->recordingErrorsJson());
        if (name == QLatin1String("get_output_profiles"))
            return c->ok(c->outputProfilesJson());
        if (name == QLatin1String("set_recording_profile")) {
            const QString profile = strArg("profile").trimmed();
            if (profile.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("profile is required."));
            const QVariantMap result = app->applyRecordingProfile(profile);
            if (!result.value(QStringLiteral("ok")).toBool()) {
                const QString err = result.value(QStringLiteral("error")).toString();
                return c->fail(err.contains(QStringLiteral("Stop recording")) ? QStringLiteral("conflict")
                                                                               : QStringLiteral("invalid_argument"), err);
            }
            QJsonObject o = QJsonObject::fromVariantMap(result);
            o.insert(QStringLiteral("recording_settings"), c->recordingSettingsJson());
            o.insert(QStringLiteral("streaming_active"), app->isStreaming());
            return c->ok(o);
        }
        if (name == QLatin1String("set_streaming_profile")) {
            const QString profile = strArg("profile").trimmed();
            if (profile.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("profile is required."));
            const QVariantMap result = app->applyStreamPreset(profile);
            if (!result.value(QStringLiteral("ok")).toBool())
                return c->fail(QStringLiteral("invalid_argument"),
                               result.value(QStringLiteral("error")).toString());
            QJsonObject o = QJsonObject::fromVariantMap(result);
            o.insert(QStringLiteral("streaming_settings"), c->streamJson());
            o.insert(QStringLiteral("recording_active"), app->isRecording());
            return c->ok(o);
        }
        if (name == QLatin1String("set_combined_profile")) {
            const QString profile = strArg("profile").trimmed();
            if (profile.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("profile is required."));
            if (const CombinedProfile *combined = findCombinedProfile(profile)) {
                if (combined->configureDestination) {
                    const AppSettings current = settings();
                    const StreamDestination *target = nullptr;
                    for (const StreamDestination &d : current.stream.destinations) {
                        if (d.provider == combined->provider) {
                            target = &d;
                            break;
                        }
                    }
                    if (target && !target->streamKey.isEmpty()
                        && (target->id != current.stream.activeDestinationId
                            || QDir::cleanPath(target->serverUrl) != QDir::cleanPath(current.stream.serverUrl))) {
                        const Result approved = requireCredentialApproval(target->serverUrl, target->name);
                        if (!approved.ok)
                            return approved;
                    }
                }
            }
            QString error;
            if (!c->applyCombinedProfileByName(profile, &error))
                return c->fail(error.contains(QStringLiteral("Stop recording")) ? QStringLiteral("conflict")
                                                                                 : QStringLiteral("invalid_argument"), error);
            const QJsonObject assessment = QJsonObject::fromVariantMap(
                app->assessOutputsFor(app->appSettings(), false));
            return c->ok(QJsonObject{{QStringLiteral("applied"), true},
                                     {QStringLiteral("profile"), profile},
                                     {QStringLiteral("recording_settings"), c->recordingSettingsJson()},
                                     {QStringLiteral("streaming_settings"), c->streamJson()},
                                     {QStringLiteral("assessment"), assessment}});
        }
        if (name == QLatin1String("check_output_feasibility")) {
            AppSettings candidate = app->appSettings();
            QString error;
            QJsonObject recPatch;
            if (a.contains(QStringLiteral("recording_width"))) recPatch[QStringLiteral("width")] = intArg("recording_width");
            if (a.contains(QStringLiteral("recording_height"))) recPatch[QStringLiteral("height")] = intArg("recording_height");
            if (a.contains(QStringLiteral("recording_fps"))) recPatch[QStringLiteral("fps")] = intArg("recording_fps");
            if (a.contains(QStringLiteral("recording_codec"))) recPatch[QStringLiteral("codec")] = strArg("recording_codec");
            if (!recPatch.isEmpty() && !c->applyVideoPatch(candidate.recordingVideo, recPatch, &error))
                return c->fail(QStringLiteral("invalid_argument"), error);
            QJsonObject streamPatch;
            if (a.contains(QStringLiteral("streaming_width"))) streamPatch[QStringLiteral("width")] = intArg("streaming_width");
            if (a.contains(QStringLiteral("streaming_height"))) streamPatch[QStringLiteral("height")] = intArg("streaming_height");
            if (a.contains(QStringLiteral("streaming_fps"))) streamPatch[QStringLiteral("fps")] = intArg("streaming_fps");
            if (a.contains(QStringLiteral("streaming_codec"))) streamPatch[QStringLiteral("codec")] = strArg("streaming_codec");
            if (!streamPatch.isEmpty() && !c->applyVideoPatch(candidate.streamingVideo, streamPatch, &error))
                return c->fail(QStringLiteral("invalid_argument"), error);
            const bool requireKey = boolArg("require_key", false);
            QJsonObject o = QJsonObject::fromVariantMap(app->assessOutputsFor(candidate, requireKey));
            o.insert(QStringLiteral("settings_unchanged"), true);
            o.insert(QStringLiteral("evaluated"), QJsonObject{
                {QStringLiteral("recording"), c->videoJson(candidate.recordingVideo)},
                {QStringLiteral("streaming"), c->videoJson(candidate.streamingVideo)}});
            return c->ok(o);
        }
        if (name == QLatin1String("get_output_diagnostics"))
            return c->ok(c->outputDiagnosticsJson());

        // ------------------------------------------------------------ recording
        if (name == QLatin1String("start_recording")) {
            if (app->isRecording())
                return c->fail(QStringLiteral("conflict"), QStringLiteral("A recording is already active."));
            app->startRecording();
            QJsonObject o = app->isRecording()
                                ? status().value(QStringLiteral("recording_status")).toObject()
                                : status();
            o.insert(QStringLiteral("started"), app->isRecording());
            o.insert(QStringLiteral("starting"), app->isBusy() && !app->isRecording());
            if (!app->isRecording())
                o.insert(QStringLiteral("note"), app->message().isEmpty()
                                                      ? QStringLiteral("Capture is starting. Poll get_recording_status.")
                                                      : c->sanitizeText(app->message()));
            return c->ok(o);
        }
        if (name == QLatin1String("stop_recording")) {
            if (!app->isRecording())
                return c->fail(QStringLiteral("conflict"), QStringLiteral("No recording is active."));
            const QString file = app->recordingStats().path;
            app->stopRecording();
            return c->ok(QJsonObject{{QStringLiteral("stopping"), true},
                                     {QStringLiteral("file"), file},
                                     {QStringLiteral("note"), QStringLiteral("The file is finalised in the background.")}});
        }
        if (name == QLatin1String("pause_recording")) {
            if (!app->isRecording())
                return c->fail(QStringLiteral("conflict"), QStringLiteral("No recording is active."));
            if (!app->pauseRecording())
                return c->fail(QStringLiteral("conflict"), QStringLiteral("The recording is already paused."));
            return c->ok(sessionStats(c, app->recordingStats(), true, true));
        }
        if (name == QLatin1String("resume_recording")) {
            if (!app->isRecording())
                return c->fail(QStringLiteral("conflict"), QStringLiteral("No recording is active."));
            if (!app->resumeRecording())
                return c->fail(QStringLiteral("conflict"), QStringLiteral("The recording is not paused."));
            return c->ok(sessionStats(c, app->recordingStats(), true, false));
        }
        if (name == QLatin1String("get_recording_status"))
            return c->ok(c->recordingStatusJson());
        if (name == QLatin1String("get_recording_settings"))
            return c->ok(c->recordingSettingsJson());
        if (name == QLatin1String("set_recording_settings")) {
            AppSettings s = settings();
            QString error;
            if (!c->applyVideoPatch(s.recordingVideo, videoOnly(a), &error))
                return c->fail(QStringLiteral("invalid_argument"), error);
            if (a.contains(QStringLiteral("destination"))) {
                QString dir = strArg("destination").trimmed();
                if (dir.startsWith(QLatin1Char('~')))
                    dir = QDir::homePath() + dir.mid(1);
                QString normalized;
                QString dirError;
                // Validate the path shape without creating it before approval.
                const bool existsOk = validateRecordingDirectory(dir, &normalized, &dirError, false);
                const QString currentRoot = QFileInfo(app->recordingsDir()).canonicalFilePath();
                const QString proposed = QDir::cleanPath(dir);
                if (!existsOk && !dirError.contains(QStringLiteral("does not exist")))
                    return c->fail(QStringLiteral("invalid_argument"), dirError);
                if (existsOk && normalized == currentRoot) {
                    // No directory change.
                } else {
                    if (c->m_permission != Permission::Full)
                        return c->fail(QStringLiteral("permission_denied"),
                                       QStringLiteral("Changing the recordings folder needs full MCP permission."));
                    if (!boolArg("confirm") && !c->m_trusted)
                        return c->fail(QStringLiteral("confirmation_required"),
                                       QStringLiteral("Ask the user, then repeat with confirm=true."));
                    const Control::ApprovalResult approval = c->requireSensitiveApproval(
                        QStringLiteral("change_recording_directory"),
                        QJsonObject{{QStringLiteral("directory"), proposed}});
                    if (!approval.ok)
                        return c->fail(approval.code, approval.message);
                    if (!validateRecordingDirectory(dir, &normalized, &dirError, true))
                        return c->fail(QStringLiteral("not_writable"), dirError);
                    s.recordingsDir = normalized;
                }
            }
            if (a.contains(QStringLiteral("container"))) {
                const QString container = strArg("container").trimmed().toLower();
                if (container != QStringLiteral("mkv") && container != QStringLiteral("mp4"))
                    return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("container must be mkv or mp4."));
                s.container = container;
            } else if (a.contains(QStringLiteral("mp4_copy"))) {
                s.container = boolArg("mp4_copy") ? QStringLiteral("mp4") : QStringLiteral("mkv");
            }
            if (a.contains(QStringLiteral("filename_template"))) {
                const QString t = strArg("filename_template").trimmed();
                if (t.isEmpty())
                    return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("filename_template cannot be empty."));
                s.filenameTemplate = t;
            }
            if (a.contains(QStringLiteral("date_format")) && !strArg("date_format").trimmed().isEmpty())
                s.dateFormat = strArg("date_format").trimmed();
            if (a.contains(QStringLiteral("time_format")) && !strArg("time_format").trimmed().isEmpty())
                s.timeFormat = strArg("time_format").trimmed();
            if (!c->validateVideo(s.recordingVideo, &error))
                return c->fail(QStringLiteral("invalid_argument"), error);
            if (!validateAudioQuality(s.recordingAudio, true, &error))
                return c->fail(QStringLiteral("invalid_argument"), error);
            apply(s);
            return c->ok(QJsonObject{{QStringLiteral("saved"), true},
                                     {QStringLiteral("applies_to"), app->isRecording() ? QStringLiteral("next recording") : QStringLiteral("next start")},
                                     {QStringLiteral("recording_settings"), c->recordingSettingsJson()}});
        }
        if (name == QLatin1String("list_recordings")) {
            const int limit = std::clamp(intArg("limit", 20), 1, 200);
            RecordingModel *model = app->recordings();
            model->setSearch(strArg("search"));
            model->setSort(strArg("sort").isEmpty() ? QStringLiteral("date") : strArg("sort"),
                           a.contains(QStringLiteral("descending")) ? boolArg("descending", true)
                                                                     : true);
            model->refresh(app->recordingsDir());
            QJsonArray items;
            for (int i = 0; i < model->count() && i < limit; ++i) {
                const QVariantMap row = model->get(i);
                QJsonObject o;
                o.insert(QStringLiteral("name"), QJsonValue::fromVariant(row.value(QStringLiteral("name"))));
                o.insert(QStringLiteral("path"), QJsonValue::fromVariant(row.value(QStringLiteral("path"))));
                o.insert(QStringLiteral("location"), QJsonValue::fromVariant(row.value(QStringLiteral("location"))));
                o.insert(QStringLiteral("size"), QJsonValue::fromVariant(row.value(QStringLiteral("sizeText"))));
                o.insert(QStringLiteral("bytes"), QJsonValue::fromVariant(row.value(QStringLiteral("sizeBytes"))));
                o.insert(QStringLiteral("duration"), QJsonValue::fromVariant(row.value(QStringLiteral("durationText"))));
                o.insert(QStringLiteral("duration_seconds"), QJsonValue::fromVariant(row.value(QStringLiteral("durationSeconds"))));
                o.insert(QStringLiteral("date"), QJsonValue::fromVariant(row.value(QStringLiteral("dateText"))));
                o.insert(QStringLiteral("modified"), QJsonValue::fromVariant(row.value(QStringLiteral("modified"))));
                o.insert(QStringLiteral("resolution"), QJsonValue::fromVariant(row.value(QStringLiteral("resolution"))));
                o.insert(QStringLiteral("fps"), QJsonValue::fromVariant(row.value(QStringLiteral("fps"))));
                o.insert(QStringLiteral("bitrate"), QJsonValue::fromVariant(row.value(QStringLiteral("bitrate"))));
                o.insert(QStringLiteral("codec"), QJsonValue::fromVariant(row.value(QStringLiteral("codec"))));
                o.insert(QStringLiteral("audio_tracks"), QJsonValue::fromVariant(row.value(QStringLiteral("audioTracks"))));
                o.insert(QStringLiteral("recovered"), QJsonValue::fromVariant(row.value(QStringLiteral("recovered"))));
                items.append(o);
            }
            return c->ok(QJsonObject{{QStringLiteral("folder"), app->recordingsDir()},
                                     {QStringLiteral("count"), model->count()},
                                     {QStringLiteral("total"), model->totalCount()},
                                     {QStringLiteral("shown"), items.size()},
                                     {QStringLiteral("search"), model->search()},
                                     {QStringLiteral("sort"), model->sortField()},
                                     {QStringLiteral("descending"), model->sortDescending()},
                                     {QStringLiteral("items"), items}});
        }
        if (name == QLatin1String("get_recording_directory"))
            return c->ok(c->readResource(QStringLiteral("recording://storage")));
        if (name == QLatin1String("set_recording_directory")) {
            AppSettings s = settings();
            if (a.contains(QStringLiteral("directory"))) {
                const QString requested = strArg("directory").trimmed();
                if (requested.isEmpty())
                    return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("directory must not be empty."));
                QString dir = requested;
                if (dir.startsWith(QLatin1Char('~')))
                    dir = QDir::homePath() + dir.mid(1);
                const QString currentRoot = QFileInfo(app->recordingsDir()).canonicalFilePath();
                QString normalized;
                QString dirError;
                const bool existsOk = validateRecordingDirectory(dir, &normalized, &dirError, false);
                const QString clean = QDir::cleanPath(dir);
                const bool same = existsOk && normalized == currentRoot;
                if (!existsOk && !dirError.contains(QStringLiteral("does not exist")))
                    return c->fail(QStringLiteral("invalid_argument"), dirError);
                if (!same) {
                    if (c->m_permission != Permission::Full)
                        return c->fail(QStringLiteral("permission_denied"),
                                       QStringLiteral("Changing the recordings folder needs full MCP permission."));
                    if (!boolArg("confirm") && !c->m_trusted)
                        return c->fail(QStringLiteral("confirmation_required"),
                                       QStringLiteral("Ask the user, then repeat with confirm=true."));
                    const Control::ApprovalResult approval = c->requireSensitiveApproval(
                        QStringLiteral("change_recording_directory"),
                        QJsonObject{{QStringLiteral("directory"), clean}});
                    if (!approval.ok)
                        return c->fail(approval.code, approval.message);
                    if (!validateRecordingDirectory(dir, &normalized, &dirError, true))
                        return c->fail(QStringLiteral("not_writable"), dirError);
                    s.recordingsDir = normalized;
                }
            }
            if (a.contains(QStringLiteral("filename_template"))) {
                const QString t = strArg("filename_template").trimmed();
                if (t.isEmpty() || t.contains(QLatin1Char('/')) || t.contains(QLatin1Char('\\'))
                    || t.contains(QStringLiteral("..")))
                    return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("filename_template must be a simple template without folders or traversal."));
                s.filenameTemplate = t;
            }
            if (a.contains(QStringLiteral("date_format")))
                s.dateFormat = strArg("date_format");
            if (a.contains(QStringLiteral("time_format")))
                s.timeFormat = strArg("time_format");
            if (a.contains(QStringLiteral("low_space_warning_gb"))) {
                const int gb = intArg("low_space_warning_gb", s.lowSpaceWarningGb);
                if (gb < 1 || gb > 1000)
                    return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("low_space_warning_gb must be between 1 and 1000."));
                s.lowSpaceWarningGb = gb;
            }
            if (a.contains(QStringLiteral("auto_cleanup")))
                s.autoCleanup = boolArg("auto_cleanup");
            if (a.contains(QStringLiteral("cleanup_keep_days"))) {
                const int days = intArg("cleanup_keep_days", s.cleanupKeepDays);
                if (days < 1 || days > 3650)
                    return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("cleanup_keep_days must be between 1 and 3650."));
                s.cleanupKeepDays = days;
            }
            apply(s);
            return c->ok(merge(c->readResource(QStringLiteral("recording://storage")),
                               QJsonObject{{QStringLiteral("saved"), true},
                                           {QStringLiteral("applies_to"),
                                            app->isRecording() ? QStringLiteral("next recording")
                                                               : QStringLiteral("next start")}}));
        }
        if (name == QLatin1String("estimate_recording_size")) {
            const AppSettings s = settings();
            const QString profile = strArg("profile").toLower();
            VideoSettings v = s.recordingVideo;
            if (profile == QLatin1String("streaming"))
                v = s.streamingVideo;
            else if (profile == QLatin1String("vr"))
                v = s.vr.video;
            else if (!profile.isEmpty() && profile != QLatin1String("recording"))
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("profile must be recording, streaming or vr."));
            QString error;
            if (!c->applyVideoPatch(v, videoOnly(a), &error))
                return c->fail(QStringLiteral("invalid_argument"), error);
            double seconds = a.value(QStringLiteral("duration_minutes")).toDouble(0.0) * 60.0;
            if (seconds <= 0.0)
                seconds = a.value(QStringLiteral("duration_seconds")).toDouble(60.0);
            seconds = std::clamp(seconds, 1.0, 30.0 * 24.0 * 3600.0);
            const int tracks = profile == QLatin1String("streaming") ? 1 : s.recordingAudio.trackCount;
            const SizeEstimate hourly = BitratePlanner::estimate(v, 192, tracks);
            const qint64 bytes = BitratePlanner::bytesForDuration(v, 192, tracks, seconds);
            QJsonObject o{{QStringLiteral("profile"), profile.isEmpty() ? QStringLiteral("recording") : profile},
                          {QStringLiteral("duration_seconds"), seconds},
                          {QStringLiteral("video_kbps"), hourly.videoKbps},
                          {QStringLiteral("audio_kbps"), hourly.audioKbps},
                          {QStringLiteral("estimated_bytes"), double(bytes)},
                          {QStringLiteral("estimated_size"), humanBytes(bytes)},
                          {QStringLiteral("per_hour_bytes"), double(hourly.bytesPerHour)},
                          {QStringLiteral("per_hour"), humanBytes(hourly.bytesPerHour)},
                          {QStringLiteral("quality_driven"), BitratePlanner::isQualityDriven(v.mode)},
                          {QStringLiteral("video"), c->videoJson(v)}};
            o.insert(QStringLiteral("note"),
                     BitratePlanner::isQualityDriven(v.mode)
                         ? QStringLiteral("Estimate only: quality and variable bitrate modes let the encoder choose the real file size.")
                         : QStringLiteral("Constant bitrate keeps the file size close to this estimate."));
            return c->ok(o);
        }
        if (name == QLatin1String("get_recording_info")) {
            QString error;
            const QString path = c->resolveRecordingPath(strArg("path"), &error);
            if (path.isEmpty())
                return c->fail(QStringLiteral("not_found"), error);
            const MediaInfo info = probeMedia(path);
            const QFileInfo fi(path);
            QJsonObject o;
            o.insert(QStringLiteral("path"), path);
            o.insert(QStringLiteral("name"), fi.fileName());
            o.insert(QStringLiteral("location"), fi.absolutePath());
            o.insert(QStringLiteral("bytes"), double(fi.size()));
            o.insert(QStringLiteral("size"), humanBytes(fi.size()));
            o.insert(QStringLiteral("modified"), fi.lastModified().toString(Qt::ISODate));
            o.insert(QStringLiteral("valid"), info.valid);
            o.insert(QStringLiteral("duration_seconds"), double(info.durationMs) / 1000.0);
            o.insert(QStringLiteral("width"), info.width);
            o.insert(QStringLiteral("height"), info.height);
            o.insert(QStringLiteral("fps"), info.fps);
            o.insert(QStringLiteral("video_codec"), info.videoCodec);
            o.insert(QStringLiteral("audio_streams"), info.audioStreams);
            o.insert(QStringLiteral("audio_codec"), info.audioCodec);
            o.insert(QStringLiteral("bitrate_kbps"), double(info.bitrateKbps));
            if (!info.valid)
                o.insert(QStringLiteral("probe_error"), info.error);
            return c->ok(o);
        }
        if (name == QLatin1String("rename_recording")) {
            QString error;
            const QString path = c->resolveRecordingPath(strArg("path"), &error);
            if (path.isEmpty())
                return c->fail(QStringLiteral("not_found"), error);
            if (!app->renameRecordingFile(path, strArg("new_name"), &error))
                return c->fail(QStringLiteral("invalid_argument"), error);
            return c->ok(QJsonObject{{QStringLiteral("renamed"), true},
                                     {QStringLiteral("name"), strArg("new_name")}});
        }
        if (name == QLatin1String("delete_recording")) {
            QString error;
            const QString path = c->resolveRecordingPath(strArg("path"), &error);
            if (path.isEmpty())
                return c->fail(QStringLiteral("not_found"), error);
            QJsonObject eligibility;
            if (!app->recordingEligibility(path, &eligibility, &error))
                return c->fail(QStringLiteral("not_removable"), error);
            if (!eligibility.value(QStringLiteral("eligible")).toBool()) {
                return c->fail(QStringLiteral("not_removable"),
                               eligibility.value(QStringLiteral("reason")).toString(
                                   QStringLiteral("The file is not a recognized Nebula recording eligible for deletion.")));
            }
            const Control::ApprovalResult approval = c->requireSensitiveApproval(
                QStringLiteral("delete_recording"),
                QJsonObject{{QStringLiteral("path"), path},
                            {QStringLiteral("name"), QFileInfo(path).fileName()}});
            if (!approval.ok)
                return c->fail(approval.code, approval.message);
            if (!app->deleteRecordingFile(path, &error))
                return c->fail(QStringLiteral("not_removable"), error);
            return c->ok(QJsonObject{{QStringLiteral("deleted"), true},
                                     {QStringLiteral("path"), path}});
        }

        // ------------------------------------------------------------- streaming
        auto parseProvider = [&](const QString &raw, StreamProvider *out) -> bool {
            const QString p = raw.trimmed().toLower();
            if (p == QLatin1String("youtube")) { *out = StreamProvider::YouTube; return true; }
            if (p == QLatin1String("twitch")) { *out = StreamProvider::Twitch; return true; }
            if (p == QLatin1String("custom")) { *out = StreamProvider::Custom; return true; }
            return false;
        };
        auto streamVideoResult = [&](const QVariantMap &patch) -> Result {
            const QVariantMap r = app->applyStreamVideo(patch);
            if (!r.value(QStringLiteral("ok")).toBool())
                return c->fail(QStringLiteral("invalid_argument"), r.value(QStringLiteral("error")).toString());
            app->saveNow();
            QJsonObject o = c->streamJson();
            o.insert(QStringLiteral("applied"), true);
            QJsonArray warnings;
            for (const QVariant &w : r.value(QStringLiteral("warnings")).toList())
                warnings.append(w.toString());
            o.insert(QStringLiteral("warnings"), warnings);
            o.insert(QStringLiteral("applies_to"), r.value(QStringLiteral("applies_to")).toString());
            return c->ok(o);
        };
        if (name == QLatin1String("get_stream_status"))
            return c->ok(c->streamStatusJson());
        if (name == QLatin1String("get_stream_settings"))
            return c->ok(c->streamJson());
        if (name == QLatin1String("set_stream_settings")) {
            AppSettings s = settings();
            const bool wantsKey = a.contains(QStringLiteral("stream_key"))
                                  && !strArg("stream_key").isEmpty();
            const bool clearsKey = boolArg("clear_stream_key");
            if (wantsKey || clearsKey) {
                if (c->m_permission != Permission::Full)
                    return c->fail(QStringLiteral("permission_denied"),
                                   QStringLiteral("Changing the stream key needs full MCP permission."));
                if (!c->m_trusted && !boolArg("confirm"))
                    return c->fail(QStringLiteral("confirmation_required"),
                                   QStringLiteral("Ask the user, then repeat with confirm=true. The key is never returned."));
            }
            const QJsonObject videoPatch = videoOnly(a);
            if (!videoPatch.isEmpty() && !app->capsReady())
                return c->fail(QStringLiteral("unavailable"),
                               QStringLiteral("Hardware capabilities are still being detected. Try again in a moment."));
            if (a.contains(QStringLiteral("provider"))) {
                StreamProvider p;
                if (!parseProvider(strArg("provider"), &p))
                    return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("provider must be youtube, twitch or custom."));
                s.stream.provider = p;
                if (!a.contains(QStringLiteral("server_url"))) {
                    if (p == StreamProvider::Custom)
                        s.stream.serverUrl.clear();
                    else
                        s.stream.serverUrl = streamServers(p).first().url;
                }
            }
            if (a.contains(QStringLiteral("server_url"))) {
                const QString url = strArg("server_url").trimmed();
                if (!url.isEmpty() && !StreamSupport::isRtmpUrl(url))
                    return c->fail(QStringLiteral("invalid_argument"),
                                   QStringLiteral("server_url must start with rtmp:// or rtmps:// and include a host."));
                s.stream.serverUrl = url;
            }
            const bool endpointChanged = s.stream.provider != settings().stream.provider
                                         || QDir::cleanPath(s.stream.serverUrl) != QDir::cleanPath(settings().stream.serverUrl);
            if (wantsKey || clearsKey || (endpointChanged && !s.stream.streamKey.isEmpty())) {
                const Result approved = requireCredentialApproval(
                    StreamSupport::serverUrlFor(s.stream), app->streamDestinationName());
                if (!approved.ok)
                    return approved;
            }
            if (a.contains(QStringLiteral("preview"))) s.stream.previewEnabled = boolArg("preview");
            if (a.contains(QStringLiteral("auto_reconnect"))) s.stream.autoReconnect = boolArg("auto_reconnect");
            auto readIntArg = [&](const char *key, int *out) -> QString {
                const QString k = QString::fromLatin1(key);
                if (!a.contains(k))
                    return {};
                const QJsonValue v = a.value(k);
                if (v.isDouble()) {
                    const double d = v.toDouble();
                    if (!std::isfinite(d) || d != std::floor(d))
                        return QStringLiteral("%1 must be an integer.").arg(k);
                    *out = int(d);
                    return {};
                }
                if (v.isString()) {
                    bool ok = false;
                    const int parsed = v.toString().toInt(&ok);
                    if (!ok)
                        return QStringLiteral("%1 must be an integer.").arg(k);
                    *out = parsed;
                    return {};
                }
                return QStringLiteral("%1 must be an integer.").arg(k);
            };
            QString optError;
            if (!(optError = readIntArg("reconnect_max_attempts", &s.stream.reconnectMaxAttempts)).isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), optError);
            if (!(optError = readIntArg("reconnect_initial_delay_ms", &s.stream.reconnectInitialDelayMs)).isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), optError);
            if (!(optError = readIntArg("reconnect_max_delay_ms", &s.stream.reconnectMaxDelayMs)).isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), optError);
            if (!(optError = readIntArg("auto_bitrate_min_kbps", &s.stream.autoBitrateMinKbps)).isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), optError);
            if (!(optError = readIntArg("auto_bitrate_max_kbps", &s.stream.autoBitrateMaxKbps)).isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), optError);
            if (s.stream.reconnectMaxAttempts < 0 || s.stream.reconnectMaxAttempts > 50)
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("reconnect_max_attempts must be between 0 and 50."));
            if (s.stream.reconnectInitialDelayMs < 250 || s.stream.reconnectInitialDelayMs > 60000)
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("reconnect_initial_delay_ms must be between 250 and 60000."));
            if (s.stream.reconnectMaxDelayMs < s.stream.reconnectInitialDelayMs
                || s.stream.reconnectMaxDelayMs > 300000)
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("reconnect_max_delay_ms must be at least the initial delay and at most 300000."));
            if (s.stream.autoBitrateMinKbps < 500 || s.stream.autoBitrateMinKbps > 200000)
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("auto_bitrate_min_kbps must be between 500 and 200000."));
            if (s.stream.autoBitrateMaxKbps < 0 || s.stream.autoBitrateMaxKbps > 200000)
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("auto_bitrate_max_kbps must be between 0 and 200000."));
            if (s.stream.autoBitrateMaxKbps > 0 && s.stream.autoBitrateMaxKbps < s.stream.autoBitrateMinKbps)
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("auto_bitrate_max_kbps must be at least auto_bitrate_min_kbps."));
            const int destMax = providerMaxKbps(s.stream.provider);
            if (s.stream.autoBitrateMinKbps > destMax || s.stream.autoBitrateMaxKbps > destMax)
                return c->fail(QStringLiteral("invalid_argument"),
                               QStringLiteral("Automatic bitrate bounds are above the destination limit of %1 kbit/s.").arg(destMax));
            QString error;
            if (!c->applyVideoPatch(s.streamingVideo, videoPatch, &error))
                return c->fail(QStringLiteral("invalid_argument"), error);
            if (wantsKey)
                s.stream.streamKey = strArg("stream_key").trimmed();
            if (clearsKey)
                s.stream.streamKey.clear();
            if (s.stream.destinations.isEmpty())
                ensureStreamDestinations(s.stream);
            if (StreamDestination *active = activeStreamDestination(s.stream)) {
                if (active->provider != s.stream.provider) {
                    const QString oldName = streamProviderName(active->provider);
                    if (active->name.compare(oldName, Qt::CaseInsensitive) == 0
                        || active->name.compare(oldName + QStringLiteral(" Live"), Qt::CaseInsensitive) == 0) {
                        active->name = s.stream.provider == StreamProvider::YouTube ? QStringLiteral("YouTube Live")
                                      : s.stream.provider == StreamProvider::Twitch ? QStringLiteral("Twitch")
                                                                                    : QStringLiteral("Custom RTMP");
                    }
                }
                active->provider = s.stream.provider;
                active->serverUrl = s.stream.serverUrl.trimmed();
                active->streamKey = s.stream.streamKey;
            }
            QStringList warnings;
            if (!videoPatch.isEmpty()
                && !StreamSupport::validateStream(s, HardwareCaps::cached(), false, &error, &warnings))
                return c->fail(QStringLiteral("invalid_argument"), error);
            apply(s);
            QJsonObject o{{QStringLiteral("saved"), true},
                          {QStringLiteral("key_configured"), !s.stream.streamKey.isEmpty()},
                          {QStringLiteral("active_destination_id"), s.stream.activeDestinationId},
                          {QStringLiteral("destination_name"), app->streamDestinationName()},
                          {QStringLiteral("key_storage"), SecretStore::available() ? QStringLiteral("system_keyring") : QStringLiteral("protected_settings_file")},
                          {QStringLiteral("warnings"), QJsonArray::fromStringList(warnings)},
                          {QStringLiteral("applies_to"), (app->isStreaming() || app->streamReconnecting()) ? QStringLiteral("next stream") : QStringLiteral("next start")}};
            return c->ok(o);
        }
        if (name == QLatin1String("start_streaming")) {
            if (app->isStreaming())
                return c->fail(QStringLiteral("conflict"), QStringLiteral("A stream is already running."));
            const AppSettings s = settings();
            const QString url = StreamSupport::serverUrlFor(s.stream);
            if (url.isEmpty() || !StreamSupport::isRtmpUrl(url))
                return c->fail(QStringLiteral("not_configured"),
                               QStringLiteral("Set a streaming destination with a valid server URL first."));
            if (s.stream.streamKey.isEmpty())
                return c->fail(QStringLiteral("not_configured"),
                               QStringLiteral("No stream key is configured. Set it in Nebula or call set_stream_settings or create_stream_destination with confirm=true."));
            if (!app->capsReady())
                return c->fail(QStringLiteral("unavailable"), QStringLiteral("Hardware capabilities are still being detected. Try again in a moment."));
            const bool localStream = isLoopbackRtmpUrl(url);
            const Control::ApprovalResult approval = c->requireSensitiveApproval(
                localStream ? QStringLiteral("start_streaming") : QStringLiteral("start_public_stream"),
                QJsonObject{{QStringLiteral("path"), StreamSupport::redactServerUrl(url)},
                            {QStringLiteral("host"), QUrl(url).host()},
                            {QStringLiteral("local_test"), localStream},
                            {QStringLiteral("detail"), localStream
                                ? QStringLiteral("Start a local test stream to %1?").arg(StreamSupport::redactServerUrl(url))
                                : QStringLiteral("Start a PUBLIC livestream to %1 (%2)? This broadcasts outside this computer.")
                                      .arg(app->streamDestinationName(), StreamSupport::redactServerUrl(url))}});
            if (!approval.ok)
                return c->fail(approval.code, approval.message);
            app->startStreaming();
            QJsonObject o = c->streamStatusJson();
            o.insert(QStringLiteral("started"), app->isStreaming());
            o.insert(QStringLiteral("starting"), app->isBusy() && !app->isStreaming());
            o.insert(QStringLiteral("reconnecting"), app->streamReconnecting());
            if (!app->isStreaming())
                o.insert(QStringLiteral("note"), c->sanitizeText(app->message()));
            if (!app->streamError().isEmpty())
                o.insert(QStringLiteral("error"), c->sanitizeText(app->streamError()));
            return c->ok(o);
        }
        if (name == QLatin1String("stop_streaming")) {
            const bool active = app->isStreaming() || app->streamReconnecting()
                                || app->streamState() == QLatin1String("Connecting")
                                || app->streamState() == QLatin1String("Reconnecting");
            if (!active)
                return c->fail(QStringLiteral("conflict"), QStringLiteral("No stream is running."));
            app->stopStreaming();
            return c->ok(QJsonObject{{QStringLiteral("stopping"), true},
                                     {QStringLiteral("stopped"), true},
                                     {QStringLiteral("live"), app->isStreaming()},
                                     {QStringLiteral("state"), app->streamState()}});
        }
        if (name == QLatin1String("get_stream_health")) {
            const MediaSession::Stats st = app->streamStats();
            const int dropped = st.droppedFrames;
            const int encoded = st.encodedFrames;
            const double ratio = encoded + dropped > 0
                                     ? double(dropped) / double(encoded + dropped) * 100.0 : 0.0;
            QJsonObject o = sessionStats(c, st, app->isStreaming(), false);
            o.insert(QStringLiteral("dropped_percent"), ratio);
            o.insert(QStringLiteral("state"), app->streamState());
            o.insert(QStringLiteral("network_dropped_frames"), st.networkDroppedFrames);
            o.insert(QStringLiteral("encoder_dropped_frames"), st.encoderDroppedFrames);
            o.insert(QStringLiteral("capture_dropped_frames"), st.captureDroppedFrames);
            o.insert(QStringLiteral("encoder_lag_frames"), st.encoderLagFrames);
            o.insert(QStringLiteral("network_stability"), st.networkStability);
            QString health = QStringLiteral("offline");
            if (app->isStreaming()) {
                if (ratio > 5.0 || (st.fps < settings().streamingVideo.fps * 0.7 && st.fps > 0)
                    || st.networkStability < 50.0)
                    health = QStringLiteral("degraded");
                else
                    health = QStringLiteral("good");
            }
            o.insert(QStringLiteral("health"), health);
            if (health == QLatin1String("degraded")) {
                QString advice = QStringLiteral("Lower the streaming bitrate, resolution or frame rate, or close GPU-heavy applications.");
                if (st.networkDroppedFrames > 0 || st.networkStability < 50.0)
                    advice = QStringLiteral("Network drops or backpressure detected. Lower the bitrate, enable automatic bitrate, or check your upload connection.");
                else if (st.encoderLagFrames > 0)
                    advice = QStringLiteral("The encoder is lagging. Prefer NVENC, lower the resolution or frame rate, or close GPU-heavy applications.");
                else if (st.captureDroppedFrames > 0)
                    advice = QStringLiteral("Capture frames are dropping. Check the capture source, compositor load and preview settings.");
                o.insert(QStringLiteral("advice"), advice);
            }
            o.insert(QStringLiteral("error"), c->sanitizeText(app->streamError()));
            o.insert(QStringLiteral("error_kind"), app->streamErrorKind());
            return c->ok(o);
        }
        if (name == QLatin1String("test_stream_connection")) {
            const AppSettings s = settings();
            QString idArg = strArg("destination_id");
            if (idArg.isEmpty())
                idArg = strArg("id");
            const StreamDestination *d = idArg.isEmpty() ? activeStreamDestination(s.stream)
                                                         : findStreamDestination(s.stream, idArg);
            if (!idArg.isEmpty() && !d)
                return c->fail(QStringLiteral("not_found"), QStringLiteral("Destination not found: %1").arg(idArg));
            QString url;
            if (d) {
                url = d->serverUrl.trimmed();
                if (url.isEmpty() && d->provider != StreamProvider::Custom)
                    url = streamProviderUrl(d->provider);
            } else {
                url = StreamSupport::serverUrlFor(s.stream);
            }
            if (!StreamSupport::isRtmpUrl(url))
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("No valid RTMP or RTMPS URL is configured."));
            QJsonObject o = QJsonObject::fromVariantMap(app->testStreamConnection(d ? d->id : QString()));
            o.insert(QStringLiteral("key_sent"), false);
            return c->ok(o);
        }
        if (name == QLatin1String("get_stream_statistics"))
            return c->ok(c->streamStatisticsJson());
        if (name == QLatin1String("get_stream_network_status"))
            return c->ok(c->streamNetworkJson());
        if (name == QLatin1String("get_stream_errors"))
            return c->ok(c->streamErrorsJson());
        if (name == QLatin1String("get_stream_encoder_capabilities"))
            return c->ok(c->streamCapabilitiesJson());
        if (name == QLatin1String("get_stream_connection_status")) {
            const QJsonObject s = c->streamStatusJson();
            QJsonObject o{{QStringLiteral("live"), app->isStreaming()},
                          {QStringLiteral("state"), app->streamState()},
                          {QStringLiteral("reconnecting"), app->streamReconnecting()},
                          {QStringLiteral("reconnect_attempt"), app->streamReconnectAttempt()},
                          {QStringLiteral("reconnect_max_attempts"), s.value(QStringLiteral("reconnect_max_attempts"))},
                          {QStringLiteral("auto_reconnect"), s.value(QStringLiteral("auto_reconnect"))},
                          {QStringLiteral("destination_id"), s.value(QStringLiteral("destination_id"))},
                          {QStringLiteral("destination_name"), s.value(QStringLiteral("destination_name"))},
                          {QStringLiteral("provider"), s.value(QStringLiteral("provider"))},
                          {QStringLiteral("key_configured"), s.value(QStringLiteral("key_configured"))},
                          {QStringLiteral("time"), s.value(QStringLiteral("time"))},
                          {QStringLiteral("bitrate"), s.value(QStringLiteral("bitrate"))},
                          {QStringLiteral("error"), c->sanitizeText(app->streamError())},
                          {QStringLiteral("error_kind"), app->streamErrorKind()}};
            return c->ok(o);
        }
        if (name == QLatin1String("get_stream_dropped_frames")) {
            const MediaSession::Stats st = app->streamStats();
            const int total = st.droppedFrames;
            const int totalFrames = st.encodedFrames + total;
            QString dominant = QStringLiteral("none");
            int maxDrops = 0;
            if (st.networkDroppedFrames > maxDrops) { maxDrops = st.networkDroppedFrames; dominant = QStringLiteral("network"); }
            if (st.encoderDroppedFrames + st.encoderLagFrames > maxDrops) { maxDrops = st.encoderDroppedFrames + st.encoderLagFrames; dominant = QStringLiteral("encoder"); }
            if (st.captureDroppedFrames > maxDrops) { maxDrops = st.captureDroppedFrames; dominant = QStringLiteral("capture"); }
            QString advice;
            if (dominant == QLatin1String("network"))
                advice = QStringLiteral("Network drops dominate: the upload path is saturating or unstable. Lower bitrate, enable automatic bitrate, or use a closer server.");
            else if (dominant == QLatin1String("encoder"))
                advice = QStringLiteral("Encoder lag dominates: use NVENC, lower resolution/FPS, or close GPU-heavy applications.");
            else if (dominant == QLatin1String("capture"))
                advice = QStringLiteral("Capture/render drops dominate: reduce capture load, disable preview, or lower the capture frame rate.");
            else
                advice = QStringLiteral("No dropped frames recorded.");
            QJsonObject o{{QStringLiteral("live"), app->isStreaming()},
                          {QStringLiteral("state"), app->streamState()},
                          {QStringLiteral("dropped_frames"), total},
                          {QStringLiteral("network_dropped_frames"), st.networkDroppedFrames},
                          {QStringLiteral("encoder_dropped_frames"), st.encoderDroppedFrames},
                          {QStringLiteral("capture_dropped_frames"), st.captureDroppedFrames},
                          {QStringLiteral("capture_lag_frames"), st.captureDroppedFrames},
                          {QStringLiteral("encoder_lag_frames"), st.encoderLagFrames},
                          {QStringLiteral("encoded_frames"), st.encodedFrames},
                          {QStringLiteral("dropped_percent"), totalFrames > 0 ? double(total) * 100.0 / totalFrames : 0.0},
                          {QStringLiteral("dominant_cause"), dominant},
                          {QStringLiteral("advice"), advice}};
            return c->ok(o);
        }
        if (name == QLatin1String("get_stream_encoder_status")) {
            const MediaSession::Stats st = app->streamStats();
            const HardwareCaps &caps = HardwareCaps::cached();
            const QJsonObject capsJson = c->streamCapabilitiesJson();
            const QString encoder = st.encoder.isEmpty() ? app->streamEncoder() : st.encoder;
            const QString lower = encoder.toLower();
            const bool hardware = lower.contains(QStringLiteral("nvenc")); // VA-API is probe-only
            QJsonObject o{{QStringLiteral("live"), app->isStreaming()},
                          {QStringLiteral("state"), app->streamState()},
                          {QStringLiteral("encoder"), encoder},
                          {QStringLiteral("hardware"), hardware},
                          {QStringLiteral("pixel_format"), st.pixelFormat},
                          {QStringLiteral("width"), st.size.isValid() ? st.size.width() : 0},
                          {QStringLiteral("height"), st.size.isValid() ? st.size.height() : 0},
                          {QStringLiteral("fps"), st.fps},
                          {QStringLiteral("encode_ms"), st.encodeMs},
                          {QStringLiteral("encoder_lag_frames"), st.encoderLagFrames},
                          {QStringLiteral("encoder_dropped_frames"), st.encoderDroppedFrames},
                          {QStringLiteral("target_kbps"), st.targetKbps},
                          {QStringLiteral("video_kbps"), st.videoKbps},
                          {QStringLiteral("hardware_h264_available"), caps.hardwareAvailable(Codec::H264)},
                          {QStringLiteral("hardware_hevc_available"), caps.hardwareAvailable(Codec::HEVC)},
                          {QStringLiteral("hardware_4k120_available"), caps.nvencHevc4k120},
                          {QStringLiteral("engine"), app->engineSummary()},
                          {QStringLiteral("note"), c->sanitizeText(st.note)},
                          {QStringLiteral("available"), capsJson.value(QStringLiteral("codecs"))}};
            return c->ok(o);
        }
        if (name == QLatin1String("list_stream_destinations"))
            return c->ok(c->streamDestinationsJson());
        if (name == QLatin1String("get_stream_destination")) {
            const QJsonObject all = c->streamDestinationsJson();
            QString idOrName = strArg("id");
            if (idOrName.isEmpty())
                idOrName = strArg("name");
            for (const QJsonValue &v : all.value(QStringLiteral("destinations")).toArray()) {
                const QJsonObject d = v.toObject();
                if (idOrName.isEmpty()
                    || d.value(QStringLiteral("id")).toString().compare(idOrName, Qt::CaseInsensitive) == 0
                    || d.value(QStringLiteral("name")).toString().compare(idOrName, Qt::CaseInsensitive) == 0) {
                    if (idOrName.isEmpty() && !d.value(QStringLiteral("active")).toBool())
                        continue;
                    QJsonObject o = d;
                    o.insert(QStringLiteral("active_destination_id"), all.value(QStringLiteral("active_destination_id")));
                    return c->ok(o);
                }
            }
            return c->fail(QStringLiteral("not_found"), QStringLiteral("Destination not found: %1").arg(idOrName));
        }
        if (name == QLatin1String("create_stream_destination")) {
            const QString nameIn = strArg("name").trimmed();
            if (nameIn.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("A destination name is required."));
            const bool wantsKey = a.contains(QStringLiteral("stream_key")) && !strArg("stream_key").isEmpty();
            if (wantsKey) {
                if (c->m_permission != Permission::Full)
                    return c->fail(QStringLiteral("permission_denied"), QStringLiteral("Storing a stream key needs full MCP permission."));
                if (!c->m_trusted && !boolArg("confirm"))
                    return c->fail(QStringLiteral("confirmation_required"), QStringLiteral("Ask the user, then repeat with confirm=true. The key is never returned."));
            }
            if (!app->capsReady())
                return c->fail(QStringLiteral("unavailable"), QStringLiteral("Hardware capabilities are still being detected. Try again in a moment."));
            StreamProvider provider = StreamProvider::YouTube;
            const QString rawProvider = strArg("provider").trimmed().toLower();
            if (!rawProvider.isEmpty()) {
                if (!parseProvider(rawProvider, &provider))
                    return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("provider must be youtube, twitch or custom."));
            } else if (!strArg("server_url").trimmed().isEmpty()) {
                const QString u = strArg("server_url").toLower();
                if (u.contains(QStringLiteral("youtube.com"))) provider = StreamProvider::YouTube;
                else if (u.contains(QStringLiteral("twitch.tv"))) provider = StreamProvider::Twitch;
                else provider = StreamProvider::Custom;
            }
            if (wantsKey) {
                QString url = strArg("server_url").trimmed();
                if (url.isEmpty() && provider != StreamProvider::Custom)
                    url = streamProviderUrl(provider);
                const Result approved = requireCredentialApproval(url, nameIn);
                if (!approved.ok)
                    return approved;
            }
            const QVariantMap r = app->createStreamDestination(nameIn, int(provider), strArg("server_url"),
                                                               wantsKey ? strArg("stream_key") : QString(),
                                                               boolArg("supports_hevc"));
            if (!r.value(QStringLiteral("ok")).toBool())
                return c->fail(QStringLiteral("invalid_argument"), r.value(QStringLiteral("error")).toString());
            const QString id = r.value(QStringLiteral("id")).toString();
            if (boolArg("activate"))
                app->setActiveStreamDestination(id);
            app->saveNow();
            QJsonObject o = QJsonObject::fromVariantMap(r.value(QStringLiteral("destination")).toMap());
            o.insert(QStringLiteral("created"), true);
            o.insert(QStringLiteral("saved"), true);
            o.insert(QStringLiteral("active"), id == app->streamDestinationId());
            o.insert(QStringLiteral("active_destination_id"), app->streamDestinationId());
            o.insert(QStringLiteral("key_storage"), SecretStore::available() ? QStringLiteral("system_keyring") : QStringLiteral("protected_settings_file"));
            return c->ok(o);
        }
        if (name == QLatin1String("update_stream_destination")) {
            const QString idArg = strArg("id").trimmed().isEmpty() ? strArg("name").trimmed() : strArg("id").trimmed();
            if (idArg.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("id is required."));
            AppSettings current = settings();
            const StreamDestination *existing = findStreamDestination(current.stream, idArg);
            if (!existing)
                return c->fail(QStringLiteral("not_found"), QStringLiteral("Destination not found: %1").arg(idArg));
            const bool replaceKey = a.contains(QStringLiteral("stream_key")) && !strArg("stream_key").isEmpty();
            const bool clearKey = boolArg("clear_key");
            if (replaceKey || clearKey) {
                if (c->m_permission != Permission::Full)
                    return c->fail(QStringLiteral("permission_denied"), QStringLiteral("Changing a stream key needs full MCP permission."));
                if (!c->m_trusted && !boolArg("confirm"))
                    return c->fail(QStringLiteral("confirmation_required"), QStringLiteral("Ask the user, then repeat with confirm=true. The key is never returned."));
            }
            if (!app->capsReady())
                return c->fail(QStringLiteral("unavailable"), QStringLiteral("Hardware capabilities are still being detected. Try again in a moment."));
            StreamProvider provider = existing->provider;
            if (a.contains(QStringLiteral("provider"))) {
                if (!parseProvider(strArg("provider"), &provider))
                    return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("provider must be youtube, twitch or custom."));
            }
            const QString name = a.contains(QStringLiteral("name")) ? strArg("name") : existing->name;
            const bool supportsHevc = a.contains(QStringLiteral("supports_hevc"))
                                          ? boolArg("supports_hevc")
                                          : (provider == StreamProvider::Custom ? existing->supportsHevc : false);
            const QString serverUrl = a.contains(QStringLiteral("server_url")) ? strArg("server_url") : QString();
            if (replaceKey || clearKey) {
                const QString effectiveUrl = serverUrl.isEmpty() ? existing->serverUrl : serverUrl;
                const Result approved = requireCredentialApproval(effectiveUrl, name);
                if (!approved.ok)
                    return approved;
            }
            const QVariantMap r = app->updateStreamDestination(existing->id, name, int(provider), serverUrl,
                                                               replaceKey ? strArg("stream_key") : QString(),
                                                               clearKey, supportsHevc);
            if (!r.value(QStringLiteral("ok")).toBool())
                return c->fail(QStringLiteral("invalid_argument"), r.value(QStringLiteral("error")).toString());
            app->saveNow();
            QJsonObject o = QJsonObject::fromVariantMap(r.value(QStringLiteral("destination")).toMap());
            o.insert(QStringLiteral("updated"), true);
            o.insert(QStringLiteral("active"), existing->id == app->streamDestinationId());
            return c->ok(o);
        }
        if (name == QLatin1String("delete_stream_destination")) {
            const QString idArg = strArg("id").trimmed().isEmpty() ? strArg("name").trimmed() : strArg("id").trimmed();
            if (idArg.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("id is required."));
            const AppSettings current = settings();
            const StreamDestination *existing = findStreamDestination(current.stream, idArg);
            if (!existing)
                return c->fail(QStringLiteral("not_found"), QStringLiteral("Destination not found: %1").arg(idArg));
            if (current.stream.destinations.size() <= 1)
                return c->fail(QStringLiteral("conflict"), QStringLiteral("The last destination cannot be deleted."));
            if (existing->id == current.stream.activeDestinationId
                && (app->isStreaming() || app->streamReconnecting() || app->streamState() == QLatin1String("Connecting")))
                return c->fail(QStringLiteral("conflict"), QStringLiteral("Stop streaming before deleting the active destination."));
            const Control::ApprovalResult approval = c->requireSensitiveApproval(
                QStringLiteral("delete_stream_credentials"),
                QJsonObject{{QStringLiteral("path"), existing->name},
                            {QStringLiteral("server_url"), StreamSupport::redactServerUrl(existing->serverUrl)},
                            {QStringLiteral("local_test"), isLoopbackRtmpUrl(existing->serverUrl)}});
            if (!approval.ok)
                return c->fail(approval.code, approval.message);
            const QString deletedId = existing->id;
            if (!app->deleteStreamDestination(deletedId))
                return c->fail(QStringLiteral("conflict"), QStringLiteral("The destination could not be deleted."));
            app->saveNow();
            return c->ok(QJsonObject{{QStringLiteral("deleted"), true},
                                     {QStringLiteral("id"), deletedId},
                                     {QStringLiteral("active_destination_id"), app->streamDestinationId()},
                                     {QStringLiteral("settings"), c->streamDestinationsJson()}});
        }
        if (name == QLatin1String("set_active_stream_destination")) {
            const QString idArg = strArg("id").trimmed().isEmpty() ? strArg("destination_id").trimmed() : strArg("id").trimmed();
            if (idArg.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("id is required."));
            const AppSettings current = settings();
            const StreamDestination *existing = findStreamDestination(current.stream, idArg);
            if (!existing)
                return c->fail(QStringLiteral("not_found"), QStringLiteral("Destination not found: %1").arg(idArg));
            if (existing->id != current.stream.activeDestinationId && !existing->streamKey.isEmpty()) {
                const Result approved = requireCredentialApproval(existing->serverUrl, existing->name);
                if (!approved.ok)
                    return approved;
            }
            if (!app->setActiveStreamDestination(existing->id))
                return c->fail(QStringLiteral("not_found"), QStringLiteral("Destination not found: %1").arg(idArg));
            app->saveNow();
            const QJsonObject d = c->streamDestinationsJson();
            return c->ok(QJsonObject{{QStringLiteral("active_destination_id"), app->streamDestinationId()},
                                     {QStringLiteral("destination_name"), app->streamDestinationName()},
                                     {QStringLiteral("key_configured"), !app->appSettings().stream.streamKey.isEmpty()},
                                     {QStringLiteral("applies_to"), (app->isStreaming() || app->streamReconnecting()) ? QStringLiteral("next stream") : QStringLiteral("next start")},
                                     {QStringLiteral("destinations"), d.value(QStringLiteral("destinations"))}});
        }
        if (name == QLatin1String("set_stream_bitrate")) {
            if (!a.contains(QStringLiteral("bitrate_kbps")))
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("bitrate_kbps is required."));
            QVariantMap patch{{QStringLiteral("bitrate_kbps"), a.value(QStringLiteral("bitrate_kbps")).toInt()}};
            if (a.contains(QStringLiteral("min_bitrate_kbps")))
                patch.insert(QStringLiteral("min_bitrate_kbps"), a.value(QStringLiteral("min_bitrate_kbps")).toInt());
            if (a.contains(QStringLiteral("max_bitrate_kbps")))
                patch.insert(QStringLiteral("max_bitrate_kbps"), a.value(QStringLiteral("max_bitrate_kbps")).toInt());
            return streamVideoResult(patch);
        }
        if (name == QLatin1String("set_stream_resolution")) {
            if (!a.contains(QStringLiteral("width")) || !a.contains(QStringLiteral("height")))
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("width and height are required."));
            return streamVideoResult(QVariantMap{{QStringLiteral("width"), a.value(QStringLiteral("width")).toInt()},
                                                 {QStringLiteral("height"), a.value(QStringLiteral("height")).toInt()}});
        }
        if (name == QLatin1String("set_stream_fps")) {
            if (!a.contains(QStringLiteral("fps")))
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("fps is required."));
            return streamVideoResult(QVariantMap{{QStringLiteral("fps"), a.value(QStringLiteral("fps")).toInt()}});
        }
        if (name == QLatin1String("set_stream_codec")) {
            const QString codec = strArg("codec").trimmed().toLower();
            if (codec != QLatin1String("h264") && codec != QLatin1String("hevc"))
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("codec must be h264 or hevc."));
            QVariantMap patch{{QStringLiteral("codec"), codec}};
            if (codec == QLatin1String("h264"))
                patch.insert(QStringLiteral("ten_bit"), false);
            return streamVideoResult(patch);
        }
        if (name == QLatin1String("set_stream_bitrate_mode")) {
            const QString mode = strArg("mode").trimmed().toLower();
            if (mode != QLatin1String("auto") && mode != QLatin1String("cbr") && mode != QLatin1String("vbr"))
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("mode must be auto, cbr or vbr."));
            return streamVideoResult(QVariantMap{{QStringLiteral("bitrate_mode"), mode}});
        }
        if (name == QLatin1String("list_stream_presets")) {
            QJsonArray presets;
            for (const QVariant &v : app->streamPresets()) {
                QJsonObject p = QJsonObject::fromVariantMap(v.toMap());
                const QJsonObject st = QJsonObject::fromVariantMap(app->streamPresetStatus(p.value(QStringLiteral("id")).toString()));
                p.insert(QStringLiteral("compatible"), st.value(QStringLiteral("ok")));
                p.insert(QStringLiteral("compatibility_error"), st.value(QStringLiteral("error")));
                p.insert(QStringLiteral("warnings"), st.value(QStringLiteral("warnings")));
                presets.append(p);
            }
            return c->ok(QJsonObject{{QStringLiteral("presets"), presets}});
        }
        if (name == QLatin1String("apply_stream_preset")) {
            const QString id = strArg("id").trimmed().isEmpty() ? strArg("name").trimmed() : strArg("id").trimmed();
            if (id.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("id is required."));
            const QVariantMap r = app->applyStreamPreset(id);
            if (!r.value(QStringLiteral("ok")).toBool()) {
                QString msg = r.value(QStringLiteral("error")).toString();
                const QVariantList warnings = r.value(QStringLiteral("warnings")).toList();
                if (!warnings.isEmpty()) {
                    QStringList ws;
                    for (const QVariant &w : warnings) ws << w.toString();
                    msg += QStringLiteral(" Warnings: ") + ws.join(QStringLiteral(" "));
                }
                return c->fail(QStringLiteral("incompatible"), msg);
            }
            app->saveNow();
            QJsonArray warnings;
            for (const QVariant &w : r.value(QStringLiteral("warnings")).toList())
                warnings.append(w.toString());
            return c->ok(QJsonObject{{QStringLiteral("applied"), true},
                                     {QStringLiteral("name"), QJsonValue::fromVariant(r.value(QStringLiteral("name")))},
                                     {QStringLiteral("warnings"), warnings},
                                     {QStringLiteral("video"), c->streamJson().value(QStringLiteral("video"))}});
        }
        if (name == QLatin1String("save_stream_preset")) {
            const QString nameIn = strArg("name").trimmed();
            if (nameIn.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("name is required."));
            const QVariantMap r = app->saveStreamPreset(nameIn);
            if (!r.value(QStringLiteral("ok")).toBool())
                return c->fail(QStringLiteral("invalid_argument"), r.value(QStringLiteral("error")).toString());
            app->saveNow();
            return c->ok(QJsonObject{{QStringLiteral("saved"), true},
                                     {QStringLiteral("id"), QJsonValue::fromVariant(r.value(QStringLiteral("id")))},
                                     {QStringLiteral("replaced"), QJsonValue::fromVariant(r.value(QStringLiteral("replaced")))}});
        }
        if (name == QLatin1String("delete_stream_preset")) {
            const QString idOrName = strArg("name").trimmed().isEmpty() ? strArg("id").trimmed() : strArg("name").trimmed();
            const VideoPreset *p = findStreamPreset(settings().customStreamPresets, idOrName);
            if (!p)
                return c->fail(QStringLiteral("not_found"), QStringLiteral("Custom streaming preset not found: %1").arg(idOrName));
            if (p->builtin)
                return c->fail(QStringLiteral("conflict"), QStringLiteral("Built-in streaming presets cannot be deleted. Save your edited copy under a new name."));
            const QString id = p->id;
            if (!app->deleteStreamPreset(id))
                return c->fail(QStringLiteral("not_found"), QStringLiteral("Custom streaming preset not found: %1").arg(idOrName));
            app->saveNow();
            return c->ok(QJsonObject{{QStringLiteral("deleted"), true}, {QStringLiteral("id"), id}});
        }

        // ----------------------------------------------------------------- audio
        auto getProfileTargets = [](AppSettings &s, const QString &raw,
                                    QVector<QPair<AudioProfile *, bool>> *out) -> QString {
            const QString profile = raw.trimmed().isEmpty() ? QStringLiteral("both")
                                                             : raw.trimmed().toLower();
            if (profile != QLatin1String("recording") && profile != QLatin1String("streaming")
                && profile != QLatin1String("both"))
                return QStringLiteral("profile must be recording, streaming or both.");
            out->clear();
            if (profile != QLatin1String("streaming"))
                out->append({&s.recordingAudio, true});
            if (profile != QLatin1String("recording"))
                out->append({&s.streamingAudio, false});
            return {};
        };
        auto applyTrackObject = [](TrackSelection &t, const QJsonObject &o) {
            if (o.contains(QStringLiteral("name")))
                t.name = o.value(QStringLiteral("name")).toString().trimmed().left(48);
            if (o.contains(QStringLiteral("enabled")))
                t.enabled = o.value(QStringLiteral("enabled")).toBool(t.enabled);
            if (o.contains(QStringLiteral("volume")))
                t.volume = std::clamp(o.value(QStringLiteral("volume")).toDouble(t.volume), 0.0, 2.0);
            if (o.contains(QStringLiteral("muted")))
                t.muted = o.value(QStringLiteral("muted")).toBool(t.muted);
            if (o.contains(QStringLiteral("desktop")))
                t.desktop = o.value(QStringLiteral("desktop")).toBool(t.desktop);
            if (o.contains(QStringLiteral("mic")))
                t.mic = o.value(QStringLiteral("mic")).toBool(t.mic);
            if (o.contains(QStringLiteral("apps")))
                t.apps = o.value(QStringLiteral("apps")).toBool(t.apps);
            if (o.contains(QStringLiteral("app_names"))) {
                t.appNames.clear();
                for (const QJsonValue &v : o.value(QStringLiteral("app_names")).toArray()) {
                    const QString n = v.toString().trimmed();
                    if (!n.isEmpty() && !t.appNames.contains(n, Qt::CaseInsensitive))
                        t.appNames.append(n);
                }
            }
        };
        auto applyMixPatch = [&](AudioProfile &p, bool recording, const QJsonObject &patch,
                                 bool mp4Target, QString *errOut) -> bool {
            AudioProfile next = p;
            auto has = [&](const char *k) { return patch.contains(QLatin1String(k)); };
            auto boolV = [&](const char *k, bool d) { return patch.value(QLatin1String(k)).toBool(d); };
            auto numV = [&](const char *k, double d) { return patch.value(QLatin1String(k)).toDouble(d); };
            auto intV = [&](const char *k, int d) {
                const QJsonValue v = patch.value(QLatin1String(k));
                return v.isString() ? v.toString().toInt() : v.toInt(d);
            };
            auto bad = [&](const QString &message) {
                if (errOut) *errOut = message;
                return false;
            };
            if (has("mic_node")) {
                QString node, label, error;
                if (!c->resolveMic(patch.value(QStringLiteral("mic_node")).toString(), &node,
                                   &label, &error))
                    return bad(error);
                next.micNode = node;
                next.micLabel = label;
                next.micEnabled = !node.isEmpty();
            }
            if (has("output_node")) {
                QString node, label, error;
                if (!c->resolveSink(patch.value(QStringLiteral("output_node")).toString(), &node,
                                    &label, &error))
                    return bad(error);
                next.desktopSink = node;
                next.desktopEnabled = !node.isEmpty();
            }
            if (has("mic_enabled")) next.micEnabled = boolV("mic_enabled", true);
            if (has("mic_volume")) next.micVolume = std::clamp(numV("mic_volume", 1.0), 0.0, 2.0);
            if (has("mic_muted")) next.micMuted = boolV("mic_muted", false);
            if (has("mic_monitor")) next.micMonitor = boolV("mic_monitor", false);
            if (has("mic_monitor_volume"))
                next.micMonitorVolume = std::clamp(numV("mic_monitor_volume", 0.6), 0.0, 2.0);
            if (has("mic_gain_db")) next.micGainDb = std::clamp(numV("mic_gain_db", 0.0), -24.0, 24.0);
            if (has("mic_noise_suppression"))
                next.micNoiseSuppression = boolV("mic_noise_suppression", false);
            if (has("mic_noise_gate_enabled"))
                next.micNoiseGateEnabled = boolV("mic_noise_gate_enabled", false);
            if (has("mic_noise_gate_threshold_db"))
                next.micNoiseGateThresholdDb =
                    std::clamp(numV("mic_noise_gate_threshold_db", -45.0), -80.0, 0.0);
            if (has("mic_compressor_enabled"))
                next.micCompressorEnabled = boolV("mic_compressor_enabled", false);
            if (has("mic_compressor_threshold_db"))
                next.micCompressorThresholdDb =
                    std::clamp(numV("mic_compressor_threshold_db", -18.0), -60.0, 0.0);
            if (has("mic_compressor_ratio"))
                next.micCompressorRatio = std::clamp(numV("mic_compressor_ratio", 3.0), 1.0, 20.0);
            if (has("mic_channel")) {
                const QString ch = patch.value(QStringLiteral("mic_channel")).toString().trimmed().toLower();
                if (ch != QStringLiteral("stereo") && ch != QStringLiteral("mono")
                    && ch != QStringLiteral("left") && ch != QStringLiteral("right"))
                    return bad(QStringLiteral("mic_channel must be stereo, mono, left or right."));
                next.micChannel = ch;
            }
            if (has("desktop_enabled")) next.desktopEnabled = boolV("desktop_enabled", true);
            if (has("desktop_volume")) next.desktopVolume = std::clamp(numV("desktop_volume", 1.0), 0.0, 2.0);
            if (has("desktop_muted")) next.desktopMuted = boolV("desktop_muted", false);
            if (has("apps_enabled")) next.appsEnabled = boolV("apps_enabled", true);
            if (has("apps_volume")) next.appsVolume = std::clamp(numV("apps_volume", 1.0), 0.0, 2.0);
            if (has("apps_muted")) next.appsMuted = boolV("apps_muted", false);
            if (has("apps_follow_default")) {
                const bool v = boolV("apps_follow_default", true);
                next.appsFollowDefault = v;
                next.appMode = v ? AppRoutingMode::ExcludeSelected : AppRoutingMode::IncludeSelected;
            }
            if (has("app_mode")) {
                AppRoutingMode mode = next.appMode;
                if (!appRoutingModeFromName(patch.value(QStringLiteral("app_mode")).toString(), &mode))
                    return bad(QStringLiteral("app_mode must be include_selected, exclude_selected or capture_all."));
                next.appMode = mode;
                next.appsFollowDefault = mode != AppRoutingMode::IncludeSelected;
            }
            if (has("audio_codec")) {
                const QString codec = patch.value(QStringLiteral("audio_codec")).toString().trimmed().toLower();
                if (codec != QStringLiteral("aac") && codec != QStringLiteral("opus"))
                    return bad(QStringLiteral("audio_codec must be aac or opus."));
                next.audioCodec = codec;
            }
            if (has("audio_sample_rate")) next.audioSampleRate = intV("audio_sample_rate", next.audioSampleRate);
            if (has("audio_channels")) next.audioChannels = intV("audio_channels", next.audioChannels);
            if (has("audio_bitrate_kbps"))
                next.audioBitrateKbps = intV("audio_bitrate_kbps", next.audioBitrateKbps);
            if (recording && has("track_count")) {
                const int n = intV("track_count", next.trackCount);
                if (n < 1 || n > 4)
                    return bad(QStringLiteral("track_count must be between 1 and 4."));
                next.trackCount = n;
                if (next.tracks.size() != 4)
                    next.tracks.resize(4);
            }
            if (recording && has("tracks")) {
                if (!patch.value(QStringLiteral("tracks")).isArray())
                    return bad(QStringLiteral("tracks must be an array."));
                const QJsonArray tracks = patch.value(QStringLiteral("tracks")).toArray();
                if (tracks.isEmpty() || tracks.size() > 4)
                    return bad(QStringLiteral("tracks must contain 1 to 4 entries."));
                if (next.tracks.size() != 4)
                    next.tracks.resize(4);
                if (!has("track_count"))
                    next.trackCount = int(tracks.size());
                for (int i = 0; i < tracks.size() && i < 4; ++i) {
                    if (!tracks.at(i).isObject())
                        return bad(QStringLiteral("Each track must be an object."));
                    TrackSelection t = next.tracks[std::min(i, 3)];
                    applyTrackObject(t, tracks.at(i).toObject());
                    next.tracks[i] = t;
                }
            }
            if (recording && mp4Target && next.audioCodec == QStringLiteral("opus"))
                return bad(QStringLiteral("Opus recordings cannot be converted to MP4. Use AAC or disable mp4_copy."));
            QString qualityError;
            if (!validateAudioQuality(next, recording, &qualityError))
                return bad(qualityError);
            p = next;
            return true;
        };
        auto appsLevelsJson = [&]() {
            QJsonArray out;
            AudioAppModel *m = app->audioApps();
            m->refresh();
            for (int i = 0; i < m->count(); ++i) {
                const QModelIndex idx = m->index(i, 0);
                out.append(QJsonObject{{QStringLiteral("app"), m->data(idx, AudioAppModel::AppNameRole).toString()},
                                       {QStringLiteral("node"), m->data(idx, AudioAppModel::NodeRole).toString()},
                                       {QStringLiteral("level"), m->data(idx, AudioAppModel::LevelRole).toDouble()}});
            }
            return out;
        };
        auto levelsJson = [&]() {
            QJsonObject o;
            o.insert(QStringLiteral("mic"), app->micLevel());
            o.insert(QStringLiteral("desktop"), app->desktopLevel());
            o.insert(QStringLiteral("applications"), app->appsLevel());
            o.insert(QStringLiteral("apps"), appsLevelsJson());
            QJsonArray recTracks;
            for (const QVariant &v : app->audioBusLevels(true))
                recTracks.append(v.toDouble());
            o.insert(QStringLiteral("recording_tracks"), recTracks);
            o.insert(QStringLiteral("recording_track_levels"), recTracks);
            QJsonArray streamTracks;
            for (const QVariant &v : app->audioBusLevels(false))
                streamTracks.append(v.toDouble());
            o.insert(QStringLiteral("streaming_tracks"), streamTracks);
            o.insert(QStringLiteral("streaming_track_levels"), streamTracks);
            o.insert(QStringLiteral("channels"), QJsonArray::fromStringList(app->audioChannelKeys()));
            return o;
        };

        if (name == QLatin1String("get_audio_status")) {
            const AppSettings s = settings();
            QJsonObject o;
            o.insert(QStringLiteral("channel_count"), app->audioChannelCount());
            o.insert(QStringLiteral("microphones"), app->micDevices().size());
            o.insert(QStringLiteral("outputs"), app->sinkDevices().size());
            o.insert(QStringLiteral("applications"), c->appsJson());
            o.insert(QStringLiteral("recording"), c->audioJson(s.recordingAudio, true));
            o.insert(QStringLiteral("streaming"), c->audioJson(s.streamingAudio, false));
            o.insert(QStringLiteral("recording_mix"), c->mixJson(s.recordingAudio));
            o.insert(QStringLiteral("streaming_mix"), c->mixJson(s.streamingAudio));
            o.insert(QStringLiteral("recording_active"), app->isRecording());
            o.insert(QStringLiteral("streaming_active"), app->isStreaming());
            o.insert(QStringLiteral("warning"), app->audioWarning());
            o.insert(QStringLiteral("default_input"), app->defaultInputDevice());
            o.insert(QStringLiteral("default_output"), app->defaultOutputDevice());
            o.insert(QStringLiteral("levels"), levelsJson());
            return c->ok(o);
        }
        if (name == QLatin1String("list_audio_devices") || name == QLatin1String("refresh_audio_devices")) {
            if (name == QLatin1String("refresh_audio_devices"))
                app->refreshAudio();
            const AppSettings s = settings();
            QJsonObject o;
            o.insert(QStringLiteral("microphones"), QJsonArray::fromVariantList(app->micDevices()));
            o.insert(QStringLiteral("outputs"), QJsonArray::fromVariantList(app->sinkDevices()));
            o.insert(QStringLiteral("default_microphone"), app->defaultInputDevice());
            o.insert(QStringLiteral("default_output"), app->defaultOutputDevice());
            o.insert(QStringLiteral("recording_mic"), s.recordingAudio.micNode);
            o.insert(QStringLiteral("streaming_mic"), s.streamingAudio.micNode);
            o.insert(QStringLiteral("recording_output"), s.recordingAudio.desktopSink);
            o.insert(QStringLiteral("streaming_output"), s.streamingAudio.desktopSink);
            o.insert(QStringLiteral("warning"), app->audioWarning());
            o.insert(QStringLiteral("refreshed"), name == QLatin1String("refresh_audio_devices"));
            return c->ok(o);
        }
        if (name == QLatin1String("get_audio_device")) {
            const QString wanted = strArg("device").trimmed();
            const QString kind = strArg("kind").trimmed().toLower();
            const bool wantInput = kind.isEmpty() || kind == QLatin1String("input")
                                   || kind == QLatin1String("microphone") || kind == QLatin1String("source");
            const bool wantOutput = kind.isEmpty() || kind == QLatin1String("output")
                                    || kind == QLatin1String("speaker") || kind == QLatin1String("sink");
            if (!wantInput && !wantOutput)
                return c->fail(QStringLiteral("invalid_argument"),
                               QStringLiteral("kind must be input, output, microphone or speaker."));
            const AppSettings s = settings();
            auto matchList = [&](const QVariantList &list, const QString &deviceKind,
                                 const QString &selectedRec, const QString &selectedStream,
                                 const QString &defaultNode) {
                QJsonArray out;
                for (const QVariant &v : list) {
                    const QVariantMap m = v.toMap();
                    const QString value = m.value(QStringLiteral("value")).toString();
                    const QString label = m.value(QStringLiteral("label")).toString();
                    if (wanted.isEmpty() || value.compare(wanted, Qt::CaseInsensitive) == 0
                        || label.compare(wanted, Qt::CaseInsensitive) == 0
                        || label.startsWith(wanted, Qt::CaseInsensitive)) {
                        QJsonObject e = QJsonObject::fromVariantMap(m);
                        e.insert(QStringLiteral("kind"), deviceKind);
                        e.insert(QStringLiteral("is_default"), value == defaultNode);
                        e.insert(QStringLiteral("selected_by_recording"),
                                 selectedRec.isEmpty() ? value == defaultNode : value == selectedRec);
                        e.insert(QStringLiteral("selected_by_streaming"),
                                 selectedStream.isEmpty() ? value == defaultNode : value == selectedStream);
                        out.append(e);
                    }
                }
                return out;
            };
            QJsonArray inputs;
            QJsonArray outputs;
            if (wantInput)
                inputs = matchList(app->micDevices(), QStringLiteral("input"),
                                   s.recordingAudio.micNode, s.streamingAudio.micNode,
                                   app->defaultInputDevice());
            if (wantOutput)
                outputs = matchList(app->sinkDevices(), QStringLiteral("output"),
                                    s.recordingAudio.desktopSink, s.streamingAudio.desktopSink,
                                    app->defaultOutputDevice());
            if (!wanted.isEmpty() && inputs.isEmpty() && outputs.isEmpty())
                return c->fail(QStringLiteral("not_found"),
                               QStringLiteral("No audio device matches: %1").arg(wanted));
            return c->ok(QJsonObject{{QStringLiteral("inputs"), inputs},
                                     {QStringLiteral("outputs"), outputs},
                                     {QStringLiteral("default_input"), app->defaultInputDevice()},
                                     {QStringLiteral("default_output"), app->defaultOutputDevice()},
                                     {QStringLiteral("recording_microphone"), s.recordingAudio.micNode},
                                     {QStringLiteral("streaming_microphone"), s.streamingAudio.micNode},
                                     {QStringLiteral("recording_output"), s.recordingAudio.desktopSink},
                                     {QStringLiteral("streaming_output"), s.streamingAudio.desktopSink}});
        }
        if (name == QLatin1String("list_audio_applications")) {
            const AppSettings s = settings();
            return c->ok(QJsonObject{{QStringLiteral("applications"), c->appsJson()},
                                     {QStringLiteral("recording_mode"), appRoutingModeName(s.recordingAudio.appMode)},
                                     {QStringLiteral("streaming_mode"), appRoutingModeName(s.streamingAudio.appMode)}});
        }
        if (name == QLatin1String("get_audio_settings")) {
            const AppSettings s = settings();
            QJsonObject o;
            o.insert(QStringLiteral("recording"), c->audioJson(s.recordingAudio, true));
            o.insert(QStringLiteral("streaming"), c->audioJson(s.streamingAudio, false));
            o.insert(QStringLiteral("recording_mix"), c->mixJson(s.recordingAudio));
            o.insert(QStringLiteral("streaming_mix"), c->mixJson(s.streamingAudio));
            o.insert(QStringLiteral("channel_count"), app->audioChannelCount());
            o.insert(QStringLiteral("warning"), app->audioWarning());
            return c->ok(o);
        }
        if (name == QLatin1String("set_audio_settings")
            || name == QLatin1String("set_recording_audio_mix")
            || name == QLatin1String("set_streaming_audio_mix")) {
            AppSettings s = settings();
            QString which = strArg("profile");
            if (name == QLatin1String("set_recording_audio_mix")) which = QStringLiteral("recording");
            else if (name == QLatin1String("set_streaming_audio_mix")) which = QStringLiteral("streaming");
            QVector<QPair<AudioProfile *, bool>> targets;
            const QString targetError = getProfileTargets(s, which, &targets);
            if (!targetError.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), targetError);
            QJsonObject patch = a;
            patch.remove(QStringLiteral("profile"));
            const bool mp4Target = s.container == QStringLiteral("mp4") || s.remuxToMp4;
            for (const auto &target : targets) {
                QString error;
                if (!applyMixPatch(*target.first, target.second, patch, mp4Target, &error))
                    return c->fail(QStringLiteral("invalid_argument"), error);
            }
            apply(s);
            QJsonObject o{{QStringLiteral("saved"), true},
                          {QStringLiteral("recording"), c->audioJson(s.recordingAudio, true)},
                          {QStringLiteral("streaming"), c->audioJson(s.streamingAudio, false)},
                          {QStringLiteral("recording_mix"), c->mixJson(s.recordingAudio)},
                          {QStringLiteral("streaming_mix"), c->mixJson(s.streamingAudio)}};
            if (name == QLatin1String("set_recording_audio_mix"))
                return c->ok(c->mixJson(s.recordingAudio));
            if (name == QLatin1String("set_streaming_audio_mix"))
                return c->ok(c->mixJson(s.streamingAudio));
            return c->ok(o);
        }
        if (name == QLatin1String("set_audio_input_device")) {
            const QString device = strArg("device").trimmed();
            if (device.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("device is required."));
            QString node, label, error;
            if (!c->resolveMic(device, &node, &label, &error))
                return c->fail(QStringLiteral("not_found"), error);
            AppSettings s = settings();
            QVector<QPair<AudioProfile *, bool>> targets;
            const QString targetError = getProfileTargets(s, strArg("profile"), &targets);
            if (!targetError.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), targetError);
            for (const auto &t : targets) {
                t.first->micNode = node;
                t.first->micLabel = label;
                t.first->micEnabled = true;
            }
            apply(s);
            return c->ok(QJsonObject{{QStringLiteral("microphone"), node},
                                     {QStringLiteral("label"), label},
                                     {QStringLiteral("profile"), strArg("profile").isEmpty() ? QStringLiteral("both") : strArg("profile").toLower()},
                                     {QStringLiteral("recording"), c->audioJson(s.recordingAudio, true)},
                                     {QStringLiteral("streaming"), c->audioJson(s.streamingAudio, false)}});
        }
        if (name == QLatin1String("set_audio_output_device")) {
            const QString device = strArg("device").trimmed();
            if (device.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("device is required."));
            QString node, label, error;
            if (!c->resolveSink(device, &node, &label, &error))
                return c->fail(QStringLiteral("not_found"), error);
            AppSettings s = settings();
            QVector<QPair<AudioProfile *, bool>> targets;
            const QString targetError = getProfileTargets(s, strArg("profile"), &targets);
            if (!targetError.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), targetError);
            for (const auto &t : targets) {
                t.first->desktopSink = node;
                t.first->desktopEnabled = true;
            }
            bool systemChanged = false;
            if (boolArg("make_default", false)) {
                QString sysError;
                if (!app->setSystemDefaultAudioDevice(false, node, &sysError))
                    return c->fail(QStringLiteral("pipewire_error"), sysError);
                systemChanged = true;
            }
            apply(s);
            return c->ok(QJsonObject{{QStringLiteral("output"), node},
                                     {QStringLiteral("label"), label},
                                     {QStringLiteral("system_default_changed"), systemChanged},
                                     {QStringLiteral("system_default_output"), app->defaultOutputDevice()},
                                     {QStringLiteral("recording_output"), s.recordingAudio.desktopSink},
                                     {QStringLiteral("streaming_output"), s.streamingAudio.desktopSink}});
        }
        if (name == QLatin1String("get_application_audio")) {
            const QString appName = strArg("app").trimmed();
            if (appName.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("app is required."));
            AudioAppModel *model = app->audioApps();
            model->refresh();
            QVector<int> rows;
            QString error;
            if (!c->resolveApp(appName, strArg("node"), &rows, &error))
                return c->fail(QStringLiteral("not_found"), error);
            const QJsonArray all = c->appsJson();
            QJsonArray found;
            for (int row : rows) {
                const QModelIndex idx = model->index(row, 0);
                const QString node = model->data(idx, AudioAppModel::NodeRole).toString();
                for (const QJsonValue &v : all) {
                    const QJsonObject e = v.toObject();
                    if (e.value(QStringLiteral("node")).toString() == node) {
                        found.append(e);
                        break;
                    }
                }
            }
            if (found.isEmpty())
                return c->fail(QStringLiteral("not_found"), error);
            QJsonObject o = found.first().toObject();
            o.insert(QStringLiteral("applications"), found);
            o.insert(QStringLiteral("count"), found.size());
            return c->ok(o);
        }
        if (name == QLatin1String("set_application_audio")
            || name == QLatin1String("set_application_volume")
            || name == QLatin1String("set_application_mute")) {
            const QString appName = strArg("app").trimmed();
            if (appName.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("app is required."));
            const QString profile = strArg("profile").isEmpty() ? QStringLiteral("both")
                                                                : strArg("profile").trimmed().toLower();
            if (profile != QLatin1String("recording") && profile != QLatin1String("streaming")
                && profile != QLatin1String("both"))
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("profile must be recording, streaming or both."));
            QVector<int> rows;
            QString error;
            if (!c->resolveApp(appName, strArg("node"), &rows, &error))
                return c->fail(QStringLiteral("not_found"), error);
            if (name == QLatin1String("set_application_volume") && !a.contains(QStringLiteral("volume")))
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("volume is required."));
            const bool hasEnabled = a.contains(QStringLiteral("enabled"));
            const bool hasVolume = a.contains(QStringLiteral("volume"));
            const bool hasMuted = a.contains(QStringLiteral("mute")) || a.contains(QStringLiteral("muted"));
            if (name == QLatin1String("set_application_mute") && !hasMuted)
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("muted (or mute) is required."));
            const bool muted = a.contains(QStringLiteral("muted")) ? boolArg("muted")
                                                                   : boolArg("mute");
            const double volume = std::clamp(a.value(QStringLiteral("volume")).toDouble(1.0), 0.0, 2.0);
            AudioAppModel *model = app->audioApps();
            const AppSettings current = settings();
            if (hasEnabled && !boolArg("enabled", true)) {
                if ((profile != QLatin1String("streaming")
                     && current.recordingAudio.appMode == AppRoutingMode::CaptureAll)
                    || (profile != QLatin1String("recording")
                        && current.streamingAudio.appMode == AppRoutingMode::CaptureAll))
                    return c->fail(QStringLiteral("conflict"),
                                   QStringLiteral("Application routing mode is capture_all for the selected mix. Switch to include_selected or exclude_selected before excluding an application."));
            }
            QJsonArray changed;
            for (int row : rows) {
                if (profile != QLatin1String("streaming")) {
                    if (hasEnabled) model->setRecEnabled(row, boolArg("enabled"));
                    if (hasVolume) model->setRecVolume(row, volume);
                    if (hasMuted) model->setRecMuted(row, muted);
                }
                if (profile != QLatin1String("recording")) {
                    if (hasEnabled) model->setStreamEnabled(row, boolArg("enabled"));
                    if (hasVolume) model->setStreamVolume(row, volume);
                    if (hasMuted) model->setStreamMuted(row, muted);
                }
                const QModelIndex idx = model->index(row, 0);
                changed.append(QJsonObject{{QStringLiteral("app"), model->data(idx, AudioAppModel::AppNameRole).toString()},
                                           {QStringLiteral("app_id"), model->data(idx, AudioAppModel::AppIdRole).toString()},
                                           {QStringLiteral("node"), model->data(idx, AudioAppModel::NodeRole).toString()},
                                           {QStringLiteral("live"), model->data(idx, AudioAppModel::LiveRole).toBool()}});
            }
            model->refresh();
            return c->ok(QJsonObject{{QStringLiteral("changed"), changed},
                                     {QStringLiteral("applications"), c->appsJson()}});
        }
        if (name == QLatin1String("set_microphone")) {
            AppSettings s = settings();
            QString node, label, error;
            if (!c->resolveMic(strArg("device"), &node, &label, &error))
                return c->fail(QStringLiteral("not_found"), error);
            QVector<QPair<AudioProfile *, bool>> targets;
            const QString targetError = getProfileTargets(s, strArg("profile"), &targets);
            if (!targetError.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), targetError);
            for (const auto &t : targets) {
                AudioProfile &p = *t.first;
                p.micNode = node;
                p.micLabel = label;
                if (a.contains(QStringLiteral("enabled"))) p.micEnabled = boolArg("enabled");
                if (a.contains(QStringLiteral("volume"))) p.micVolume = std::clamp(a.value(QStringLiteral("volume")).toDouble(1.0), 0.0, 2.0);
            }
            apply(s);
            return c->ok(QJsonObject{{QStringLiteral("microphone"), node},
                                     {QStringLiteral("label"), label}});
        }
        if (name == QLatin1String("get_microphone_settings")) {
            const AppSettings s = settings();
            const QString which = strArg("profile").trimmed().toLower();
            if (!which.isEmpty() && which != QLatin1String("recording") && which != QLatin1String("streaming"))
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("profile must be recording or streaming."));
            QJsonObject o;
            if (which.isEmpty() || which == QLatin1String("recording"))
                o.insert(QStringLiteral("recording"), c->audioJson(s.recordingAudio, true));
            if (which.isEmpty() || which == QLatin1String("streaming"))
                o.insert(QStringLiteral("streaming"), c->audioJson(s.streamingAudio, false));
            o.insert(QStringLiteral("devices"), QJsonArray::fromVariantList(app->micDevices()));
            o.insert(QStringLiteral("default_input"), app->defaultInputDevice());
            return c->ok(o);
        }
        if (name == QLatin1String("set_microphone_settings")) {
            AppSettings s = settings();
            QVector<QPair<AudioProfile *, bool>> targets;
            const QString targetError = getProfileTargets(s, strArg("profile"), &targets);
            if (!targetError.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), targetError);
            QJsonObject patch;
            const QString device = !strArg("device").isEmpty() ? strArg("device") : strArg("mic_node");
            if (!device.isEmpty() || a.contains(QStringLiteral("device")) || a.contains(QStringLiteral("mic_node")))
                patch.insert(QStringLiteral("mic_node"), device);
            auto copy = [&](const char *from, const char *to) {
                if (a.contains(QLatin1String(from))) patch.insert(QLatin1String(to), a.value(QLatin1String(from)));
            };
            copy("enabled", "mic_enabled");
            copy("volume", "mic_volume");
            copy("muted", "mic_muted");
            copy("monitor", "mic_monitor");
            copy("monitor_volume", "mic_monitor_volume");
            copy("gain_db", "mic_gain_db");
            copy("noise_suppression", "mic_noise_suppression");
            copy("noise_gate_enabled", "mic_noise_gate_enabled");
            copy("noise_gate_threshold_db", "mic_noise_gate_threshold_db");
            copy("compressor_enabled", "mic_compressor_enabled");
            copy("compressor_threshold_db", "mic_compressor_threshold_db");
            copy("compressor_ratio", "mic_compressor_ratio");
            copy("channel", "mic_channel");
            for (const auto &t : targets) {
                QString error;
                if (!applyMixPatch(*t.first, t.second, patch, false, &error))
                    return c->fail(QStringLiteral("invalid_argument"), error);
            }
            apply(s);
            return c->ok(QJsonObject{{QStringLiteral("saved"), true},
                                     {QStringLiteral("microphone_settings"), c->readResource(QStringLiteral("audio://microphone"))},
                                     {QStringLiteral("recording"), c->audioJson(s.recordingAudio, true)},
                                     {QStringLiteral("streaming"), c->audioJson(s.streamingAudio, false)}});
        }
        if (name == QLatin1String("set_microphone_mute")) {
            if (!a.contains(QStringLiteral("muted")) && !a.contains(QStringLiteral("mute")))
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("muted (or mute) is required."));
            AppSettings s = settings();
            QVector<QPair<AudioProfile *, bool>> targets;
            const QString targetError = getProfileTargets(s, strArg("profile"), &targets);
            if (!targetError.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), targetError);
            const bool muted = a.contains(QStringLiteral("muted")) ? boolArg("muted") : boolArg("mute");
            QJsonObject patch{{QStringLiteral("mic_muted"), muted}};
            for (const auto &t : targets) {
                QString error;
                if (!applyMixPatch(*t.first, t.second, patch, false, &error))
                    return c->fail(QStringLiteral("invalid_argument"), error);
            }
            apply(s);
            return c->ok(QJsonObject{{QStringLiteral("saved"), true},
                                     {QStringLiteral("muted"), muted},
                                     {QStringLiteral("recording"), c->audioJson(s.recordingAudio, true)},
                                     {QStringLiteral("streaming"), c->audioJson(s.streamingAudio, false)}});
        }
        if (name == QLatin1String("set_microphone_gain")) {
            if (!a.contains(QStringLiteral("gain_db")))
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("gain_db is required."));
            AppSettings s = settings();
            QVector<QPair<AudioProfile *, bool>> targets;
            const QString targetError = getProfileTargets(s, strArg("profile"), &targets);
            if (!targetError.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), targetError);
            const double gain = std::clamp(a.value(QStringLiteral("gain_db")).toDouble(0.0), -24.0, 24.0);
            for (const auto &t : targets)
                t.first->micGainDb = gain;
            apply(s);
            return c->ok(QJsonObject{{QStringLiteral("saved"), true},
                                     {QStringLiteral("gain_db"), gain},
                                     {QStringLiteral("recording"), c->audioJson(s.recordingAudio, true)},
                                     {QStringLiteral("streaming"), c->audioJson(s.streamingAudio, false)}});
        }
        if (name == QLatin1String("set_audio_source_volume")) {
            const QString source = strArg("source").trimmed().toLower();
            if (source != QLatin1String("mic") && source != QLatin1String("microphone")
                && source != QLatin1String("desktop") && source != QLatin1String("apps")
                && source != QLatin1String("application") && source != QLatin1String("app"))
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("source must be mic, desktop, apps or application."));
            if (!a.contains(QStringLiteral("volume")))
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("volume is required."));
            const double volume = std::clamp(a.value(QStringLiteral("volume")).toDouble(1.0), 0.0, 2.0);
            const QString profile = strArg("profile").trimmed().isEmpty() ? QStringLiteral("both")
                                                                           : strArg("profile").trimmed().toLower();
            if (profile != QLatin1String("recording") && profile != QLatin1String("streaming")
                && profile != QLatin1String("both"))
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("profile must be recording, streaming or both."));
            if (source == QLatin1String("application") || source == QLatin1String("app")) {
                const QString appName = strArg("app").trimmed();
                if (appName.isEmpty())
                    return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("app is required for an application source."));
                QVector<int> rows;
                QString error;
                if (!c->resolveApp(appName, strArg("node"), &rows, &error))
                    return c->fail(QStringLiteral("not_found"), error);
                AudioAppModel *model = app->audioApps();
                for (int row : rows) {
                    if (profile != QLatin1String("streaming")) model->setRecVolume(row, volume);
                    if (profile != QLatin1String("recording")) model->setStreamVolume(row, volume);
                }
                model->refresh();
                return c->ok(QJsonObject{{QStringLiteral("saved"), true},
                                         {QStringLiteral("source"), QStringLiteral("application")},
                                         {QStringLiteral("app"), appName},
                                         {QStringLiteral("volume"), volume},
                                         {QStringLiteral("recording"), c->audioJson(settings().recordingAudio, true)},
                                         {QStringLiteral("streaming"), c->audioJson(settings().streamingAudio, false)}});
            }
            AppSettings s = settings();
            QVector<QPair<AudioProfile *, bool>> targets;
            const QString targetError = getProfileTargets(s, profile, &targets);
            if (!targetError.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), targetError);
            QJsonObject patch;
            if (source == QLatin1String("mic") || source == QLatin1String("microphone"))
                patch.insert(QStringLiteral("mic_volume"), volume);
            else if (source == QLatin1String("desktop"))
                patch.insert(QStringLiteral("desktop_volume"), volume);
            else
                patch.insert(QStringLiteral("apps_volume"), volume);
            for (const auto &t : targets) {
                QString error;
                if (!applyMixPatch(*t.first, t.second, patch, false, &error))
                    return c->fail(QStringLiteral("invalid_argument"), error);
            }
            apply(s);
            return c->ok(QJsonObject{{QStringLiteral("saved"), true},
                                     {QStringLiteral("source"), source},
                                     {QStringLiteral("volume"), volume},
                                     {QStringLiteral("recording_mix"), c->mixJson(s.recordingAudio)},
                                     {QStringLiteral("streaming_mix"), c->mixJson(s.streamingAudio)}});
        }
        if (name == QLatin1String("set_audio_source_enabled")) {
            const QString source = strArg("source").trimmed().toLower();
            if (source != QLatin1String("mic") && source != QLatin1String("microphone")
                && source != QLatin1String("desktop") && source != QLatin1String("apps")
                && source != QLatin1String("application") && source != QLatin1String("app"))
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("source must be mic, desktop, apps or application."));
            if (!a.contains(QStringLiteral("enabled")))
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("enabled is required."));
            const bool enabled = boolArg("enabled");
            const QString profile = strArg("profile").trimmed().isEmpty() ? QStringLiteral("both")
                                                                           : strArg("profile").trimmed().toLower();
            if (profile != QLatin1String("recording") && profile != QLatin1String("streaming")
                && profile != QLatin1String("both"))
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("profile must be recording, streaming or both."));
            if (source == QLatin1String("application") || source == QLatin1String("app")) {
                const QString appName = strArg("app").trimmed();
                if (appName.isEmpty())
                    return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("app is required for an application source."));
                QVector<int> rows;
                QString error;
                if (!c->resolveApp(appName, strArg("node"), &rows, &error))
                    return c->fail(QStringLiteral("not_found"), error);
                const AppSettings current = settings();
                if (!enabled
                    && ((profile != QLatin1String("streaming")
                         && current.recordingAudio.appMode == AppRoutingMode::CaptureAll)
                        || (profile != QLatin1String("recording")
                            && current.streamingAudio.appMode == AppRoutingMode::CaptureAll)))
                    return c->fail(QStringLiteral("conflict"),
                                   QStringLiteral("Application routing mode is capture_all for the selected mix. Switch to include_selected or exclude_selected before excluding an application."));
                AudioAppModel *model = app->audioApps();
                for (int row : rows) {
                    if (profile != QLatin1String("streaming")) model->setRecEnabled(row, enabled);
                    if (profile != QLatin1String("recording")) model->setStreamEnabled(row, enabled);
                }
                model->refresh();
                return c->ok(QJsonObject{{QStringLiteral("saved"), true},
                                         {QStringLiteral("source"), QStringLiteral("application")},
                                         {QStringLiteral("app"), appName},
                                         {QStringLiteral("enabled"), enabled},
                                         {QStringLiteral("recording"), c->audioJson(settings().recordingAudio, true)},
                                         {QStringLiteral("streaming"), c->audioJson(settings().streamingAudio, false)}});
            }
            AppSettings s = settings();
            QVector<QPair<AudioProfile *, bool>> targets;
            const QString targetError = getProfileTargets(s, profile, &targets);
            if (!targetError.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), targetError);
            QJsonObject patch;
            if (source == QLatin1String("mic") || source == QLatin1String("microphone"))
                patch.insert(QStringLiteral("mic_enabled"), enabled);
            else if (source == QLatin1String("desktop"))
                patch.insert(QStringLiteral("desktop_enabled"), enabled);
            else
                patch.insert(QStringLiteral("apps_enabled"), enabled);
            for (const auto &t : targets) {
                QString error;
                if (!applyMixPatch(*t.first, t.second, patch, false, &error))
                    return c->fail(QStringLiteral("invalid_argument"), error);
            }
            apply(s);
            return c->ok(QJsonObject{{QStringLiteral("saved"), true},
                                     {QStringLiteral("source"), source},
                                     {QStringLiteral("enabled"), enabled},
                                     {QStringLiteral("recording_mix"), c->mixJson(s.recordingAudio)},
                                     {QStringLiteral("streaming_mix"), c->mixJson(s.streamingAudio)}});
        }
        if (name == QLatin1String("set_audio_exclusions")) {
            const QString profile = strArg("profile").trimmed().isEmpty() ? QStringLiteral("both")
                                                                           : strArg("profile").trimmed().toLower();
            AppSettings s = settings();
            QVector<QPair<AudioProfile *, bool>> targets;
            const QString targetError = getProfileTargets(s, profile, &targets);
            if (!targetError.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), targetError);
            if (!a.contains(QStringLiteral("excluded")) || !a.value(QStringLiteral("excluded")).isArray())
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("excluded must be an array of application names."));
            QJsonArray excludedList = a.value(QStringLiteral("excluded")).toArray();
            QSet<QString> excluded;
            for (const QJsonValue &v : excludedList) {
                const QString name = v.toString().trimmed().toLower();
                if (!name.isEmpty())
                    excluded.insert(name);
            }
            auto isExcludedName = [&](const AppSelection &sel) {
                return excluded.contains(sel.appName.trimmed().toLower())
                       || (!sel.appId.isEmpty() && excluded.contains(sel.appId.trimmed().toLower()))
                       || (!sel.nodeName.isEmpty() && excluded.contains(sel.nodeName.trimmed().toLower()));
            };
            auto nameExcluded = [&](const QString &app, const QString &appId, const QString &node) {
                return excluded.contains(app.trimmed().toLower())
                       || (!appId.isEmpty() && excluded.contains(appId.trimmed().toLower()))
                       || (!node.isEmpty() && excluded.contains(node.trimmed().toLower()));
            };
            AudioAppModel *model = app->audioApps();
            model->refresh();
            struct RowInfo { QString app, appId, node, display, icon; int pid = 0; };
            QVector<RowInfo> liveRows;
            for (int row = 0; row < model->count(); ++row) {
                const QModelIndex idx = model->index(row, 0);
                if (!model->data(idx, AudioAppModel::LiveRole).toBool())
                    continue;
                RowInfo r;
                r.app = model->data(idx, AudioAppModel::AppNameRole).toString();
                r.appId = model->data(idx, AudioAppModel::AppIdRole).toString();
                r.node = model->data(idx, AudioAppModel::NodeRole).toString();
                r.display = model->data(idx, AudioAppModel::DisplayRole).toString();
                r.icon = model->data(idx, AudioAppModel::IconRole).toString();
                r.pid = model->data(idx, AudioAppModel::ProcessIdRole).toInt();
                liveRows.append(r);
            }
            QJsonArray changed;
            QJsonArray unknown;
            for (const auto &t : targets) {
                AudioProfile &p = *t.first;
                p.appMode = AppRoutingMode::ExcludeSelected;
                p.appsFollowDefault = true;
                // In exclude-selected mode every saved application is included
                // unless it appears in this list, including applications that
                // are not running right now.
                for (AppSelection &sel : p.apps) {
                    const bool isExcluded = isExcludedName(sel);
                    sel.enabled = !isExcluded;
                    sel.volume = std::clamp(sel.volume, 0.0, 2.0);
                }
                for (const RowInfo &r : liveRows) {
                    const bool isExcluded = nameExcluded(r.app, r.appId, r.node);
                    double oldVolume = 1.0;
                    bool oldMuted = false;
                    const AppSelection *sel = findAppSelection(p, r.app, r.node, r.appId);
                    if (sel) { oldVolume = sel->volume; oldMuted = sel->muted; }
                    setAppSelection(p, r.app, r.node, r.display, !isExcluded, oldVolume, r.appId,
                                    r.icon, r.pid);
                    if (oldMuted) {
                        for (AppSelection &sel2 : p.apps)
                            if ((!r.node.isEmpty() && sel2.nodeName == r.node)
                                || (!r.appId.isEmpty() && sel2.appId.compare(r.appId, Qt::CaseInsensitive) == 0))
                                sel2.muted = true;
                    }
                }
                // Keep explicit excluded names that are not running so the
                // choice still applies when the application starts later.
                for (const QJsonValue &raw : excludedList) {
                    const QString name = raw.toString().trimmed();
                    if (name.isEmpty())
                        continue;
                    bool found = false;
                    for (const AppSelection &sel : std::as_const(p.apps))
                        if (sel.appName.compare(name, Qt::CaseInsensitive) == 0
                            || sel.appId.compare(name, Qt::CaseInsensitive) == 0
                            || sel.nodeName.compare(name, Qt::CaseInsensitive) == 0)
                            found = true;
                    for (const RowInfo &r : liveRows)
                        if (r.app.compare(name, Qt::CaseInsensitive) == 0
                            || r.appId.compare(name, Qt::CaseInsensitive) == 0
                            || r.node.compare(name, Qt::CaseInsensitive) == 0)
                            found = true;
                    if (!found) {
                        setAppSelection(p, name, QString(), name, false, 1.0, QString(), QString(), 0);
                        unknown.append(name);
                    }
                }
            }
            for (const RowInfo &r : liveRows) {
                const bool isExcluded = nameExcluded(r.app, r.appId, r.node);
                changed.append(QJsonObject{{QStringLiteral("app"), r.app},
                                           {QStringLiteral("app_id"), r.appId},
                                           {QStringLiteral("node"), r.node},
                                           {QStringLiteral("included"), !isExcluded}});
            }
            apply(s);
            model->refresh();
            return c->ok(QJsonObject{{QStringLiteral("saved"), true},
                                     {QStringLiteral("mode"), appRoutingModeName(s.recordingAudio.appMode)},
                                     {QStringLiteral("applications"), changed},
                                     {QStringLiteral("unknown_names"), unknown},
                                     {QStringLiteral("recording"), c->audioJson(s.recordingAudio, true)},
                                     {QStringLiteral("streaming"), c->audioJson(s.streamingAudio, false)}});
        }
        if (name == QLatin1String("get_audio_tracks")) {
            const AppSettings s = settings();
            const QJsonObject ajson = c->audioJson(s.recordingAudio, true);
            return c->ok(QJsonObject{{QStringLiteral("tracks"), ajson.value(QStringLiteral("tracks"))},
                                     {QStringLiteral("track_count"), s.recordingAudio.trackCount},
                                     {QStringLiteral("audio_codec"), s.recordingAudio.audioCodec},
                                     {QStringLiteral("audio_sample_rate"), s.recordingAudio.audioSampleRate},
                                     {QStringLiteral("audio_channels"), s.recordingAudio.audioChannels},
                                     {QStringLiteral("audio_bitrate_kbps"), s.recordingAudio.audioBitrateKbps},
                                     {QStringLiteral("container"), s.container},
                                     {QStringLiteral("remux_to_mp4"), s.remuxToMp4}});
        }
        if (name == QLatin1String("set_audio_tracks")) {
            AppSettings s = settings();
            AudioProfile &p = s.recordingAudio;
            if (p.tracks.size() != 4)
                p.tracks.resize(4);
            if (a.contains(QStringLiteral("tracks"))) {
                if (!a.value(QStringLiteral("tracks")).isArray())
                    return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("tracks must be an array."));
                const QJsonArray arr = a.value(QStringLiteral("tracks")).toArray();
                if (arr.isEmpty() || arr.size() > 4)
                    return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("tracks must contain 1 to 4 entries."));
                for (int i = 0; i < arr.size(); ++i) {
                    if (!arr.at(i).isObject())
                        return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("Each track must be an object."));
                    TrackSelection t = p.tracks[i];
                    applyTrackObject(t, arr.at(i).toObject());
                    p.tracks[i] = t;
                }
                if (!a.contains(QStringLiteral("track_count")))
                    p.trackCount = int(arr.size());
            }
            if (a.contains(QStringLiteral("track_count"))) {
                const int n = intArg("track_count", p.trackCount);
                if (n < 1 || n > 4)
                    return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("track_count must be between 1 and 4."));
                p.trackCount = n;
            }
            p.trackCount = std::clamp(p.trackCount, 1, 4);
            apply(s);
            return c->ok(QJsonObject{{QStringLiteral("saved"), true},
                                     {QStringLiteral("tracks"), c->readResource(QStringLiteral("audio://tracks"))}});
        }
        if (name == QLatin1String("create_audio_track")) {
            AppSettings s = settings();
            AudioProfile &p = s.recordingAudio;
            if (p.trackCount >= 4)
                return c->fail(QStringLiteral("conflict"), QStringLiteral("Nebula supports at most 4 audio tracks. Delete one first."));
            if (p.tracks.size() != 4)
                p.tracks.resize(4);
            const int index = p.trackCount;
            TrackSelection t;
            t.desktop = false;
            t.mic = false;
            t.apps = false;
            t.enabled = true;
            t.volume = 1.0;
            t.muted = false;
            t.name = strArg("name").trimmed().left(48);
            if (t.name.isEmpty())
                t.name = QStringLiteral("Track %1").arg(index + 1);
            p.tracks[index] = t;
            p.trackCount = std::clamp(p.trackCount + 1, 1, 4);
            apply(s);
            return c->ok(QJsonObject{{QStringLiteral("created"), true},
                                     {QStringLiteral("index"), index},
                                     {QStringLiteral("name"), t.name},
                                     {QStringLiteral("tracks"), c->readResource(QStringLiteral("audio://tracks"))}});
        }
        if (name == QLatin1String("delete_audio_track")) {
            if (!a.contains(QStringLiteral("index")))
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("index is required."));
            AppSettings s = settings();
            AudioProfile &p = s.recordingAudio;
            const int index = intArg("index", -1);
            if (p.trackCount <= 1)
                return c->fail(QStringLiteral("conflict"), QStringLiteral("At least one recording track is required."));
            if (index < 0 || index >= p.trackCount)
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("index must be between 0 and %1.").arg(p.trackCount - 1));
            if (p.tracks.size() != 4)
                p.tracks.resize(4);
            for (int i = index; i < p.trackCount - 1; ++i)
                p.tracks[i] = p.tracks[i + 1];
            TrackSelection emptyTrack;
            emptyTrack.desktop = false;
            emptyTrack.mic = false;
            emptyTrack.apps = false;
            emptyTrack.name.clear();
            emptyTrack.enabled = true;
            emptyTrack.volume = 1.0;
            emptyTrack.muted = false;
            emptyTrack.appNames.clear();
            p.tracks[p.trackCount - 1] = emptyTrack;
            --p.trackCount;
            apply(s);
            return c->ok(QJsonObject{{QStringLiteral("deleted"), true},
                                     {QStringLiteral("index"), index},
                                     {QStringLiteral("tracks"), c->readResource(QStringLiteral("audio://tracks"))}});
        }
        if (name == QLatin1String("assign_audio_source_to_track")) {
            if (!a.contains(QStringLiteral("index")) || !a.contains(QStringLiteral("source")))
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("index and source are required."));
            AppSettings s = settings();
            AudioProfile &p = s.recordingAudio;
            const int index = intArg("index", -1);
            if (index < 0 || index >= p.trackCount)
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("index must be between 0 and %1.").arg(p.trackCount - 1));
            if (p.tracks.size() != 4)
                p.tracks.resize(4);
            TrackSelection &t = p.tracks[index];
            const bool enabled = a.contains(QStringLiteral("enabled")) ? boolArg("enabled") : true;
            QString source = strArg("source").trimmed();
            const QString low = source.toLower();
            if (low == QLatin1String("desktop"))
                t.desktop = enabled;
            else if (low == QLatin1String("mic") || low == QLatin1String("microphone"))
                t.mic = enabled;
            else if (low == QLatin1String("apps") || low == QLatin1String("applications"))
                t.apps = enabled;
            else {
                QString appName;
                if (low.startsWith(QStringLiteral("app:")))
                    appName = source.mid(4).trimmed();
                else if (low == QLatin1String("app") || low == QLatin1String("application"))
                    appName = strArg("app").trimmed();
                if (appName.isEmpty())
                    return c->fail(QStringLiteral("invalid_argument"),
                                   QStringLiteral("source must be desktop, mic, apps, application or app:<name>."));
                QVector<int> rows;
                QString error;
                if (!c->resolveApp(appName, strArg("node"), &rows, &error))
                    return c->fail(QStringLiteral("not_found"), error);
                // Store the canonical display name when available so the saved
                // assignment survives a restarted process with a new node.
                const AudioAppModel *model = app->audioApps();
                const QModelIndex idx = model->index(rows.first(), 0);
                const QString canonical = model->data(idx, AudioAppModel::AppNameRole).toString();
                appName = canonical.isEmpty() ? appName : canonical;
                int found = -1;
                for (int i = 0; i < t.appNames.size(); ++i)
                    if (t.appNames.at(i).compare(appName, Qt::CaseInsensitive) == 0)
                        found = i;
                if (enabled && found < 0)
                    t.appNames.append(appName);
                else if (!enabled && found >= 0)
                    t.appNames.removeAt(found);
            }
            apply(s);
            return c->ok(QJsonObject{{QStringLiteral("saved"), true},
                                     {QStringLiteral("index"), index},
                                     {QStringLiteral("source"), source},
                                     {QStringLiteral("enabled"), enabled},
                                     {QStringLiteral("tracks"), c->readResource(QStringLiteral("audio://tracks"))}});
        }
        if (name == QLatin1String("get_recording_audio_mix"))
            return c->ok(c->mixJson(settings().recordingAudio));
        if (name == QLatin1String("get_streaming_audio_mix"))
            return c->ok(c->mixJson(settings().streamingAudio));
        if (name == QLatin1String("set_stream_audio_exclusions")) {
            if (!a.contains(QStringLiteral("excluded")))
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("excluded is required."));
            QJsonObject nested{{QStringLiteral("profile"), QStringLiteral("streaming")},
                                {QStringLiteral("excluded"), a.value(QStringLiteral("excluded"))}};
            const Result r = ControlTools::invoke(c, QStringLiteral("set_audio_exclusions"), nested);
            if (!r.ok)
                return r;
            const AppSettings s = settings();
            return c->ok(QJsonObject{{QStringLiteral("saved"), true},
                                     {QStringLiteral("profile"), QStringLiteral("streaming")},
                                     {QStringLiteral("excluded"), a.value(QStringLiteral("excluded"))},
                                     {QStringLiteral("streaming_mix"), c->mixJson(s.streamingAudio)},
                                     {QStringLiteral("streaming_audio"), c->audioJson(s.streamingAudio, false)},
                                     {QStringLiteral("recording_mix"), c->mixJson(s.recordingAudio)}});
        }
        if (name == QLatin1String("set_stream_audio_volume")) {
            const QString source = strArg("source").trimmed().toLower();
            if (source != QLatin1String("mic") && source != QLatin1String("desktop")
                && source != QLatin1String("apps") && source != QLatin1String("application") && source != QLatin1String("app"))
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("source must be mic, desktop, apps or application."));
            if (!a.contains(QStringLiteral("volume")) || !a.value(QStringLiteral("volume")).isDouble())
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("volume is required."));
            QJsonObject nested{{QStringLiteral("source"), source == QLatin1String("app") ? QStringLiteral("application") : source},
                               {QStringLiteral("volume"), a.value(QStringLiteral("volume"))},
                               {QStringLiteral("profile"), QStringLiteral("streaming")}};
            if (source == QLatin1String("application") || source == QLatin1String("app")) {
                if (strArg("app").trimmed().isEmpty())
                    return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("app is required when source is application."));
                nested.insert(QStringLiteral("app"), strArg("app"));
            }
            const Result r = ControlTools::invoke(c, QStringLiteral("set_audio_source_volume"), nested);
            if (!r.ok)
                return r;
            const AppSettings s = settings();
            return c->ok(QJsonObject{{QStringLiteral("saved"), true},
                                     {QStringLiteral("profile"), QStringLiteral("streaming")},
                                     {QStringLiteral("source"), source},
                                     {QStringLiteral("volume"), a.value(QStringLiteral("volume"))},
                                     {QStringLiteral("streaming_mix"), c->mixJson(s.streamingAudio)},
                                     {QStringLiteral("streaming_audio"), c->audioJson(s.streamingAudio, false)},
                                     {QStringLiteral("recording_mix"), c->mixJson(s.recordingAudio)}});
        }
        if (name == QLatin1String("set_stream_audio_source")) {
            const QString source = strArg("source").trimmed().toLower();
            if (source != QLatin1String("mic") && source != QLatin1String("desktop")
                && source != QLatin1String("apps") && source != QLatin1String("application") && source != QLatin1String("app"))
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("source must be mic, desktop, apps or application."));
            const bool hasDevice = a.contains(QStringLiteral("device"));
            const bool hasEnabled = a.contains(QStringLiteral("enabled"));
            const bool hasMuted = a.contains(QStringLiteral("muted"));
            const bool hasVolume = a.contains(QStringLiteral("volume"));
            if (!hasDevice && !hasEnabled && !hasMuted && !hasVolume)
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("Provide at least one of device, enabled, muted or volume."));
            if (source == QLatin1String("application") || source == QLatin1String("app")) {
                const QString appName = strArg("app").trimmed();
                if (appName.isEmpty())
                    return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("app is required when source is application."));
                if (hasDevice)
                    return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("device is only valid for mic or desktop sources."));
                if (hasEnabled) {
                    const Result r = ControlTools::invoke(c, QStringLiteral("set_audio_source_enabled"),
                                                          QJsonObject{{QStringLiteral("source"), QStringLiteral("application")},
                                                                      {QStringLiteral("app"), appName},
                                                                      {QStringLiteral("enabled"), boolArg("enabled")},
                                                                      {QStringLiteral("profile"), QStringLiteral("streaming")}});
                    if (!r.ok)
                        return r;
                }
                if (hasMuted) {
                    const Result r = ControlTools::invoke(c, QStringLiteral("set_application_mute"),
                                                          QJsonObject{{QStringLiteral("app"), appName},
                                                                      {QStringLiteral("muted"), boolArg("muted")},
                                                                      {QStringLiteral("profile"), QStringLiteral("streaming")}});
                    if (!r.ok)
                        return r;
                }
                if (hasVolume) {
                    if (!a.value(QStringLiteral("volume")).isDouble())
                        return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("volume must be a number."));
                    const Result r = ControlTools::invoke(c, QStringLiteral("set_audio_source_volume"),
                                                          QJsonObject{{QStringLiteral("source"), QStringLiteral("application")},
                                                                      {QStringLiteral("app"), appName},
                                                                      {QStringLiteral("volume"), a.value(QStringLiteral("volume"))},
                                                                      {QStringLiteral("profile"), QStringLiteral("streaming")}});
                    if (!r.ok)
                        return r;
                }
            } else {
                if (hasDevice && source == QLatin1String("apps"))
                    return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("device is only valid for mic, desktop or one application."));
                QJsonObject patch{{QStringLiteral("profile"), QStringLiteral("streaming")}};
                if (source == QLatin1String("mic")) {
                    if (hasDevice) patch.insert(QStringLiteral("mic_node"), strArg("device"));
                    if (hasEnabled) patch.insert(QStringLiteral("mic_enabled"), boolArg("enabled"));
                    if (hasMuted) patch.insert(QStringLiteral("mic_muted"), boolArg("muted"));
                    if (hasVolume) {
                        if (!a.value(QStringLiteral("volume")).isDouble())
                            return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("volume must be a number."));
                        patch.insert(QStringLiteral("mic_volume"), a.value(QStringLiteral("volume")));
                    }
                } else if (source == QLatin1String("desktop")) {
                    if (hasDevice) patch.insert(QStringLiteral("output_node"), strArg("device"));
                    if (hasEnabled) patch.insert(QStringLiteral("desktop_enabled"), boolArg("enabled"));
                    if (hasMuted) patch.insert(QStringLiteral("desktop_muted"), boolArg("muted"));
                    if (hasVolume) {
                        if (!a.value(QStringLiteral("volume")).isDouble())
                            return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("volume must be a number."));
                        patch.insert(QStringLiteral("desktop_volume"), a.value(QStringLiteral("volume")));
                    }
                } else {
                    if (hasEnabled) patch.insert(QStringLiteral("apps_enabled"), boolArg("enabled"));
                    if (hasMuted) patch.insert(QStringLiteral("apps_muted"), boolArg("muted"));
                    if (hasVolume) {
                        if (!a.value(QStringLiteral("volume")).isDouble())
                            return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("volume must be a number."));
                        patch.insert(QStringLiteral("apps_volume"), a.value(QStringLiteral("volume")));
                    }
                }
                const Result r = ControlTools::invoke(c, QStringLiteral("set_audio_settings"), patch);
                if (!r.ok)
                    return r;
            }
            const AppSettings s = settings();
            return c->ok(QJsonObject{{QStringLiteral("saved"), true},
                                     {QStringLiteral("profile"), QStringLiteral("streaming")},
                                     {QStringLiteral("source"), source},
                                     {QStringLiteral("streaming_mix"), c->mixJson(s.streamingAudio)},
                                     {QStringLiteral("streaming_audio"), c->audioJson(s.streamingAudio, false)},
                                     {QStringLiteral("recording_mix"), c->mixJson(s.recordingAudio)}});
        }
        if (name == QLatin1String("get_audio_levels"))
            return c->ok(levelsJson());
        if (name == QLatin1String("get_audio_routing")) {
            QJsonObject o = c->readResource(QStringLiteral("audio://routing"));
            o.insert(QStringLiteral("applications"), c->appsJson());
            o.insert(QStringLiteral("warning"), app->audioWarning());
            return c->ok(o);
        }
        if (name == QLatin1String("get_audio_diagnostics")) {
            const AppSettings s = settings();
            const QStringList keys = app->audioChannelKeys();
            auto micDiag = [&](const AudioProfile &p, const QString &mix) {
                const bool present = p.micNode.isEmpty() ? false
                                                         : app->micDevices().size() > 0
                                                               && app->micDeviceValues().contains(p.micNode);
                const bool captured = keys.contains(QStringLiteral("mic:") + p.micNode);
                QJsonObject d;
                d.insert(QStringLiteral("mix"), mix);
                d.insert(QStringLiteral("selected"), p.micNode);
                d.insert(QStringLiteral("label"), p.micLabel);
                d.insert(QStringLiteral("device_present"), present);
                d.insert(QStringLiteral("enabled"), p.micEnabled);
                d.insert(QStringLiteral("muted"), p.micMuted);
                d.insert(QStringLiteral("capture_channel_open"), captured);
                d.insert(QStringLiteral("volume"), p.micVolume);
                d.insert(QStringLiteral("gain_db"), p.micGainDb);
                d.insert(QStringLiteral("noise_suppression"), p.micNoiseSuppression);
                d.insert(QStringLiteral("noise_gate_enabled"), p.micNoiseGateEnabled);
                d.insert(QStringLiteral("compressor_enabled"), p.micCompressorEnabled);
                d.insert(QStringLiteral("monitor"), p.micMonitor);
                d.insert(QStringLiteral("level"), app->audioChannelLevel(QStringLiteral("mic:") + p.micNode));
                QJsonArray issues;
                if (p.micNode.isEmpty()) issues.append(QStringLiteral("No microphone is selected."));
                else if (!present) issues.append(QStringLiteral("The selected microphone is not connected."));
                if (p.micEnabled && p.micMuted) issues.append(QStringLiteral("The microphone is muted."));
                if (p.micVolume <= 0.001) issues.append(QStringLiteral("The microphone volume is zero."));
                if (p.micEnabled && present && !p.micMuted && p.micVolume > 0.001 && !captured)
                    issues.append(QStringLiteral("The microphone is selected but no capture channel is open yet; refresh devices or restart audio."));
                d.insert(QStringLiteral("issues"), issues);
                return d;
            };
            QJsonObject o;
            o.insert(QStringLiteral("engine_running"), true);
            o.insert(QStringLiteral("channel_count"), app->audioChannelCount());
            o.insert(QStringLiteral("channel_keys"), QJsonArray::fromStringList(keys));
            o.insert(QStringLiteral("microphones"), app->micDevices().size());
            o.insert(QStringLiteral("outputs"), app->sinkDevices().size());
            o.insert(QStringLiteral("default_input"), app->defaultInputDevice());
            o.insert(QStringLiteral("default_output"), app->defaultOutputDevice());
            o.insert(QStringLiteral("warning"), app->audioWarning());
            o.insert(QStringLiteral("microphone"), QJsonObject{{QStringLiteral("recording"), micDiag(s.recordingAudio, QStringLiteral("recording"))},
                                                              {QStringLiteral("streaming"), micDiag(s.streamingAudio, QStringLiteral("streaming"))}});
            o.insert(QStringLiteral("application_modes"), QJsonObject{{QStringLiteral("recording"), appRoutingModeName(s.recordingAudio.appMode)},
                                                                     {QStringLiteral("streaming"), appRoutingModeName(s.streamingAudio.appMode)}});
            o.insert(QStringLiteral("applications"), c->appsJson());
            o.insert(QStringLiteral("recording_active"), app->isRecording());
            o.insert(QStringLiteral("streaming_active"), app->isStreaming());
            QJsonArray warnings;
            if (!app->audioWarning().isEmpty()) warnings.append(app->audioWarning());
            if (app->micDevices().isEmpty()) warnings.append(QStringLiteral("PipeWire reported no audio inputs."));
            if (app->sinkDevices().isEmpty()) warnings.append(QStringLiteral("PipeWire reported no audio outputs."));
            if (!validateAudioQuality(s.recordingAudio, true)) warnings.append(QStringLiteral("The recording audio quality is not supported."));
            if (!validateAudioQuality(s.streamingAudio, false)) warnings.append(QStringLiteral("The streaming audio quality is not supported."));
            o.insert(QStringLiteral("warnings"), warnings);
            o.insert(QStringLiteral("apps_requested"), strArg("app"));
            return c->ok(o);
        }

        // ----------------------------------------------------------------- video
        if (name == QLatin1String("get_video_settings")) {
            const AppSettings s = settings();
            const QString which = strArg("profile").toLower();
            QJsonObject o;
            if (which.isEmpty() || which == QLatin1String("recording"))
                o.insert(QStringLiteral("recording"), c->videoJson(s.recordingVideo));
            if (which.isEmpty() || which == QLatin1String("streaming"))
                o.insert(QStringLiteral("streaming"), c->videoJson(s.streamingVideo));
            if (which.isEmpty() || which == QLatin1String("vr"))
                o.insert(QStringLiteral("vr"), c->videoJson(s.vr.video));
            if (o.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("profile must be recording, streaming or vr."));
            o.insert(QStringLiteral("caps_ready"), app->capsReady());
            o.insert(QStringLiteral("engine"), app->engineSummary());
            return c->ok(o);
        }
        if (name == QLatin1String("set_video_settings")) {
            const QString which = strArg("profile").toLower();
            AppSettings s = settings();
            VideoSettings *target = nullptr;
            if (which == QLatin1String("recording")) target = &s.recordingVideo;
            else if (which == QLatin1String("streaming")) target = &s.streamingVideo;
            else if (which == QLatin1String("vr")) target = &s.vr.video;
            else return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("profile must be recording, streaming or vr."));
            QString error;
            if (!c->applyVideoPatch(*target, videoOnly(a), &error))
                return c->fail(QStringLiteral("invalid_argument"), error);
            apply(s);
            return c->ok(QJsonObject{{QStringLiteral("saved"), true},
                                     {QStringLiteral("profile"), which},
                                     {QStringLiteral("video"), c->videoJson(*target)},
                                     {QStringLiteral("applies_to"),
                                      app->isRecording() || app->isStreaming()
                                          ? QStringLiteral("next session; the active session keeps its settings")
                                          : QStringLiteral("next start")}});
        }
        if (name == QLatin1String("list_video_presets")) {
            QJsonArray presets;
            auto entry = [c](const VideoPreset &p) {
                return QJsonObject{{QStringLiteral("id"), p.id},
                                   {QStringLiteral("name"), p.name},
                                   {QStringLiteral("builtin"), p.builtin},
                                   {QStringLiteral("note"), p.note},
                                   {QStringLiteral("summary"),
                                    QStringLiteral("%1x%2 · %3 FPS · %4 · %5")
                                        .arg(p.video.width)
                                        .arg(p.video.height)
                                        .arg(p.video.fps)
                                        .arg(codecName(p.video.codec))
                                        .arg(bitrateModeName(p.video.mode))},
                                   {QStringLiteral("video"), c->videoJson(p.video)}};
            };
            for (const VideoPreset &p : builtInVideoPresets())
                presets.append(entry(p));
            for (const VideoPreset &p : settings().customPresets)
                presets.append(entry(p));
            return c->ok(QJsonObject{{QStringLiteral("presets"), presets},
                                     {QStringLiteral("custom_count"), settings().customPresets.size()}});
        }
        if (name == QLatin1String("set_video_preset")) {
            const QString which = strArg("profile").toLower();
            if (which != QLatin1String("recording") && which != QLatin1String("streaming")
                && which != QLatin1String("vr"))
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("profile must be recording, streaming or vr."));
            AppSettings s = settings();
            const VideoPreset *preset = findVideoPreset(s.customPresets, strArg("preset"));
            if (!preset)
                return c->fail(QStringLiteral("not_found"), QStringLiteral("Unknown video preset: %1").arg(strArg("preset")));
            VideoSettings v = preset->video;
            if (preset->video.fps >= 120 && preset->video.width >= 3840
                && !caps().value(QStringLiteral("hevc_4k120")).toBool()) {
                return c->fail(QStringLiteral("capability"),
                               QStringLiteral("4K 120 FPS needs NVENC HEVC on this machine."));
            }
            QString error;
            if (!c->validateVideo(v, &error))
                return c->fail(QStringLiteral("capability"), error);
            if (which == QLatin1String("recording")) s.recordingVideo = v;
            else if (which == QLatin1String("streaming")) s.streamingVideo = v;
            else s.vr.video = v;
            apply(s);
            return c->ok(QJsonObject{{QStringLiteral("saved"), true},
                                     {QStringLiteral("profile"), which},
                                     {QStringLiteral("preset"), preset->name},
                                     {QStringLiteral("id"), preset->id},
                                     {QStringLiteral("video"), c->videoJson(v)},
                                     {QStringLiteral("applies_to"),
                                      app->isRecording() || app->isStreaming()
                                          ? QStringLiteral("next session")
                                          : QStringLiteral("next start")}});
        }
        if (name == QLatin1String("create_video_preset")) {
            const QString presetName = strArg("name").trimmed();
            if (presetName.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("name is required."));
            const AppSettings current = settings();
            if (const VideoPreset *existing = findVideoPreset(current.customPresets, presetName)) {
                return c->fail(QStringLiteral("conflict"),
                               QStringLiteral("A preset named %1 already exists (id %2).")
                                   .arg(existing->name, existing->id));
            }
            AppSettings s = current;
            VideoSettings v = s.recordingVideo;
            if (!strArg("based_on").isEmpty()) {
                const VideoPreset *base = findVideoPreset(s.customPresets, strArg("based_on"));
                if (!base)
                    return c->fail(QStringLiteral("not_found"),
                                   QStringLiteral("Unknown base preset: %1").arg(strArg("based_on")));
                v = base->video;
            } else if (a.contains(QStringLiteral("copy_current"))
                       && !a.value(QStringLiteral("copy_current")).toBool(true)) {
                v = VideoSettings{};
            }
            QString error;
            if (!c->applyVideoPatch(v, videoOnly(a), &error))
                return c->fail(QStringLiteral("invalid_argument"), error);
            if (!c->validateVideo(v, &error))
                return c->fail(QStringLiteral("capability"), error);
            VideoPreset p;
            p.name = presetName;
            p.id = QStringLiteral("custom-")
                   + presetName.toLower().replace(QRegularExpression(QStringLiteral("[^a-z0-9]+")),
                                                  QStringLiteral("-"));
            const QString baseId = p.id;
            for (int n = 2; findVideoPreset(s.customPresets, p.id); ++n)
                p.id = baseId + QLatin1Char('-') + QString::number(n);
            p.video = v;
            p.note = QStringLiteral("User preset.");
            s.customPresets.append(p);
            apply(s);
            return c->ok(QJsonObject{{QStringLiteral("created"), true},
                                     {QStringLiteral("id"), p.id},
                                     {QStringLiteral("name"), p.name},
                                     {QStringLiteral("video"), c->videoJson(p.video)}});
        }
        if (name == QLatin1String("update_video_preset")) {
            AppSettings s = settings();
            const QString key = strArg("id");
            int found = -1;
            for (int i = 0; i < s.customPresets.size(); ++i) {
                const VideoPreset &p = s.customPresets.at(i);
                if (p.id.compare(key, Qt::CaseInsensitive) == 0
                    || p.name.compare(key, Qt::CaseInsensitive) == 0) {
                    found = i;
                    break;
                }
            }
            if (found < 0) {
                if (findVideoPreset(QVector<VideoPreset>{}, key))
                    return c->fail(QStringLiteral("conflict"), QStringLiteral("Built-in presets cannot be changed. Save a copy first."));
                return c->fail(QStringLiteral("not_found"), QStringLiteral("Unknown user preset: %1").arg(key));
            }
            VideoPreset &p = s.customPresets[found];
            const QString newName = strArg("name").trimmed();
            if (!newName.isEmpty() && newName.compare(p.name, Qt::CaseInsensitive) != 0) {
                const VideoPreset *other = findVideoPreset(s.customPresets, newName);
                if (other && other->id != p.id)
                    return c->fail(QStringLiteral("conflict"), QStringLiteral("Another preset already uses that name."));
                p.name = newName;
            }
            QString error;
            if (!c->applyVideoPatch(p.video, videoOnly(a), &error))
                return c->fail(QStringLiteral("invalid_argument"), error);
            if (!c->validateVideo(p.video, &error))
                return c->fail(QStringLiteral("capability"), error);
            apply(s);
            return c->ok(QJsonObject{{QStringLiteral("updated"), true},
                                     {QStringLiteral("id"), p.id},
                                     {QStringLiteral("name"), p.name},
                                     {QStringLiteral("video"), c->videoJson(p.video)}});
        }
        if (name == QLatin1String("delete_video_preset")) {
            AppSettings s = settings();
            const QString key = strArg("id");
            for (int i = 0; i < s.customPresets.size(); ++i) {
                const VideoPreset &p = s.customPresets.at(i);
                if (p.id.compare(key, Qt::CaseInsensitive) == 0
                    || p.name.compare(key, Qt::CaseInsensitive) == 0) {
                    const QString removed = p.name;
                    s.customPresets.removeAt(i);
                    apply(s);
                    return c->ok(QJsonObject{{QStringLiteral("deleted"), true},
                                             {QStringLiteral("name"), removed}});
                }
            }
            if (findVideoPreset(QVector<VideoPreset>{}, key))
                return c->fail(QStringLiteral("conflict"), QStringLiteral("Built-in presets cannot be deleted."));
            return c->fail(QStringLiteral("not_found"), QStringLiteral("Unknown user preset: %1").arg(key));
        }

        // -------------------------------------------------------------------- VR
        if (name == QLatin1String("get_vr_status")) {
            QJsonObject o = c->vrJson();
            o.insert(QStringLiteral("runtime_detected"),
                     !app->vrStatusMap().value(QStringLiteral("active_runtime")).toString().isEmpty());
            o.insert(QStringLiteral("window_probe_supported"), app->vrWindowProbeSupported());
            o.insert(QStringLiteral("window_probe_error"), app->vrWindowProbeError());
            return c->ok(o);
        }
        if (name == QLatin1String("list_vr_sources")) {
            QJsonObject o = c->vrJson();
            o.insert(QStringLiteral("runtime_detected"), !app->vrRuntime().isEmpty());
            o.insert(QStringLiteral("sources"), QJsonArray::fromVariantList(app->vrSources()));
            o.insert(QStringLiteral("suggested"), c->sourceJson(app->suggestedVrMirror()));
            o.insert(QStringLiteral("selected_source"),
                     QJsonObject::fromVariantMap(app->vrStatusMap().value(QStringLiteral("selected_source")).toMap()));
            o.insert(QStringLiteral("mirror_note"), app->vrStatusMap().value(QStringLiteral("mirror_note")).toString());
            o.insert(QStringLiteral("window_probe_supported"), app->vrWindowProbeSupported());
            o.insert(QStringLiteral("window_probe_error"), app->vrWindowProbeError());
            o.insert(QStringLiteral("note"), QStringLiteral("The VR mirror is the game's desktop window or the display. WiVRn does not create a mirror window itself; select a detected window, a display, or the diagnostic test pattern. Direct OpenXR and stereo sources are listed as unsupported."));
            return c->ok(o);
        }
        if (name == QLatin1String("get_vr_settings")) {
            return c->ok(c->vrJson());
        }
        if (name == QLatin1String("set_vr_source")) {
            if (app->isRecording() || app->isStreaming())
                return c->fail(QStringLiteral("conflict"), QStringLiteral("Stop recording and streaming before changing the VR source."));
            CaptureKind kind = CaptureKind::VrMirror;
            if (a.contains(QStringLiteral("kind")) && !c->kindFromName(strArg("kind"), &kind))
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("kind must be vr, desktop or window."));
            SourceSettings src;
            src.kind = kind;
            src.label = strArg("label").isEmpty() ? QStringLiteral("VR mirror window") : strArg("label");
            src.pipewireNode = strArg("node");
            if (a.contains(QStringLiteral("token"))) src.restoreToken = strArg("token");
            QString error;
            if (!app->setVrSource(src, QString(), QString(), 0, 0, 0, &error, false))
                return c->fail(QStringLiteral("invalid_argument"), error);
            return c->ok(QJsonObject{{QStringLiteral("saved"), true},
                                     {QStringLiteral("mirror"), c->sourceJson(app->appSettings().vr.mirror)},
                                     {QStringLiteral("note"), QStringLiteral("Start recording to capture the mirror. The portal may ask the user to approve the window.")}});
        }
        if (name == QLatin1String("set_vr_settings")) {
            AppSettings s = settings();
            if (a.contains(QStringLiteral("enabled"))) s.vr.enabled = boolArg("enabled");
            if (a.contains(QStringLiteral("auto_switch"))) s.vr.autoSwitch = boolArg("auto_switch");
            if (a.contains(QStringLiteral("profile_name"))) s.vr.profileName = strArg("profile_name");
            if (a.contains(QStringLiteral("record_mirror_while_streaming")))
                s.vr.recordMirrorWhileStreaming = boolArg("record_mirror_while_streaming");
            QString error;
            if (!c->applyVideoPatch(s.vr.video, videoOnly(a), &error))
                return c->fail(QStringLiteral("invalid_argument"), error);
            apply(s);
            return c->ok(QJsonObject{{QStringLiteral("saved"), true},
                                     {QStringLiteral("vr"), c->vrJson()}});
        }
        if (name == QLatin1String("get_vr_runtime") || name == QLatin1String("get_openxr_status"))
            return c->ok(QJsonObject::fromVariantMap(app->vrOpenXrMap()));
        if (name == QLatin1String("get_wivrn_status") || name == QLatin1String("get_wivrn_diagnostics"))
            return c->ok(QJsonObject::fromVariantMap(app->vrWivrnMap()));
        if (name == QLatin1String("get_vr_session")) {
            const QVariantMap s = app->vrStatusMap();
            return c->ok(QJsonObject{
                {QStringLiteral("session"), QJsonObject::fromVariantMap(s.value(QStringLiteral("session")).toMap())},
                {QStringLiteral("headset"), QJsonObject::fromVariantMap(s.value(QStringLiteral("headset")).toMap())},
                {QStringLiteral("application"), QJsonObject::fromVariantMap(s.value(QStringLiteral("application")).toMap())},
                {QStringLiteral("session_state"), s.value(QStringLiteral("session_state")).toString()},
                {QStringLiteral("session_running"), s.value(QStringLiteral("session_running")).toBool()},
                {QStringLiteral("headset_connected"), s.value(QStringLiteral("headset_connected")).toBool()},
                {QStringLiteral("vr_active"), s.value(QStringLiteral("active")).toBool()},
                {QStringLiteral("mirror_note"), s.value(QStringLiteral("mirror_note")).toString()},
                {QStringLiteral("mirror_window_present"), s.value(QStringLiteral("mirror_window_present")).toBool()},
                {QStringLiteral("mirror_missing"), s.value(QStringLiteral("mirror_missing")).toBool()}});
        }
        if (name == QLatin1String("get_vr_application")) {
            const QVariantMap s = app->vrStatusMap();
            return c->ok(QJsonObject{
                {QStringLiteral("application"), QJsonObject::fromVariantMap(s.value(QStringLiteral("application")).toMap())},
                {QStringLiteral("applications"), QJsonArray::fromVariantList(s.value(QStringLiteral("applications")).toList())},
                {QStringLiteral("windows"), QJsonArray::fromVariantList(s.value(QStringLiteral("windows")).toList())},
                {QStringLiteral("mirror_note"), s.value(QStringLiteral("mirror_note")).toString()}});
        }
        if (name == QLatin1String("get_headset_status")) {
            const QVariantMap s = app->vrStatusMap();
            const QVariantMap h = s.value(QStringLiteral("headset")).toMap();
            QJsonObject o = QJsonObject::fromVariantMap(h);
            o.insert(QStringLiteral("headset"), QJsonObject::fromVariantMap(h));
            o.insert(QStringLiteral("connected"), s.value(QStringLiteral("headset_connected")).toBool());
            o.insert(QStringLiteral("session_running"), s.value(QStringLiteral("session_running")).toBool());
            o.insert(QStringLiteral("system_name"), s.value(QStringLiteral("system_name")).toString());
            o.insert(QStringLiteral("headset_name"), s.value(QStringLiteral("headset_name")).toString());
            return c->ok(o);
        }
        if (name == QLatin1String("get_vr_capture_status"))
            return c->ok(QJsonObject::fromVariantMap(app->vrCaptureInfoMap()));
        if (name == QLatin1String("get_vr_performance"))
            return c->ok(QJsonObject::fromVariantMap(app->vrPerformanceMap()));
        if (name == QLatin1String("get_vr_diagnostics"))
            return c->ok(QJsonObject::fromVariantMap(app->vrDiagnosticsMap()));
        if (name == QLatin1String("get_vr_audio_settings"))
            return c->ok(QJsonObject::fromVariantMap(app->vrAudioSettingsMap()));
        if (name == QLatin1String("list_vr_audio_devices")) {
            return c->ok(QJsonObject{
                {QStringLiteral("devices"), QJsonArray::fromVariantList(app->vrAudioDevices())},
                {QStringLiteral("settings"), QJsonObject::fromVariantMap(app->vrAudioSettingsMap())}});
        }
        if (name == QLatin1String("get_vr_capture_source")) {
            const AppSettings s = settings();
            const QVariantMap aMap = app->vrSourceAssessment(s.vr.mirror, s.vr.video);
            return c->ok(QJsonObject{
                {QStringLiteral("source"), c->sourceJson(s.vr.mirror)},
                {QStringLiteral("selected_source"), QJsonObject::fromVariantMap(app->vrStatusMap().value(QStringLiteral("selected_source")).toMap())},
                {QStringLiteral("assessment"), QJsonObject::fromVariantMap(aMap)},
                {QStringLiteral("available"), aMap.value(QStringLiteral("available")).toBool()},
                {QStringLiteral("reason"), aMap.value(QStringLiteral("reason")).toString()},
                {QStringLiteral("warnings"), QJsonArray::fromStringList(aMap.value(QStringLiteral("warnings")).toStringList())}});
        }
        if (name == QLatin1String("get_vr_capture_settings")) {
            const AppSettings s = settings();
            const QVariantMap info = app->vrCaptureInfoMap();
            return c->ok(QJsonObject{
                {QStringLiteral("video"), c->videoJson(s.vr.video)},
                {QStringLiteral("streaming_video"), c->videoJson(s.streamingVideo)},
                {QStringLiteral("capture_mode"), s.vr.captureMode},
                {QStringLiteral("stop_on_session_end"), s.vr.stopOnSessionEnd},
                {QStringLiteral("auto_recover_capture"), s.vr.autoRecoverCapture},
                {QStringLiteral("source"), QJsonObject::fromVariantMap(info.value(QStringLiteral("source")).toMap())},
                {QStringLiteral("capture"), QJsonObject::fromVariantMap(info)},
                {QStringLiteral("warnings"), QJsonArray::fromStringList(info.value(QStringLiteral("warnings")).toStringList())}});
        }
        if (name == QLatin1String("refresh_vr_sources"))
            return c->ok(QJsonObject::fromVariantMap(app->refreshVrSources()));
        if (name == QLatin1String("list_vr_profiles")) {
            const AppSettings s = settings();
            return c->ok(QJsonObject{
                {QStringLiteral("profiles"), QJsonArray::fromVariantList(app->vrProfiles())},
                {QStringLiteral("active_profile_id"), s.vr.activeProfileId.isEmpty() ? s.vr.profileName : s.vr.activeProfileId},
                {QStringLiteral("active_profile_name"), s.vr.profileName},
                {QStringLiteral("default_profile_id"), QStringLiteral("vr-1440p60-hevc")}});
        }
        if (name == QLatin1String("get_vr_profile")) {
            const QString key = strArg("id");
            for (const QVariant &v : app->vrProfiles()) {
                const QJsonObject p = QJsonObject::fromVariantMap(v.toMap());
                if (p.value(QStringLiteral("id")).toString().compare(key, Qt::CaseInsensitive) == 0
                    || p.value(QStringLiteral("name")).toString().compare(key, Qt::CaseInsensitive) == 0)
                    return c->ok(QJsonObject{{QStringLiteral("profile"), p}, {QStringLiteral("found"), true}});
            }
            return c->fail(QStringLiteral("not_found"), QStringLiteral("VR profile was not found: %1").arg(key));
        }

        if (name == QLatin1String("set_vr_capture_source")) {
            if (app->isRecording() || app->isStreaming())
                return c->fail(QStringLiteral("conflict"), QStringLiteral("Stop recording and streaming before changing the VR capture source."));
            if (a.contains(QStringLiteral("id")) && strArg("id").trimmed().size() > 0) {
                const QString id = strArg("id");
                if (!app->selectVrSource(id))
                    return c->fail(QStringLiteral("source_unavailable"), app->message());
                const AppSettings s2 = settings();
                const QVariantMap aMap = app->vrSourceAssessment(s2.vr.mirror, s2.vr.video);
                return c->ok(QJsonObject{
                    {QStringLiteral("selected"), true},
                    {QStringLiteral("source"), c->sourceJson(s2.vr.mirror)},
                    {QStringLiteral("selected_source"), QJsonObject::fromVariantMap(app->vrStatusMap().value(QStringLiteral("selected_source")).toMap())},
                    {QStringLiteral("assessment"), QJsonObject::fromVariantMap(aMap)},
                    {QStringLiteral("warnings"), QJsonArray::fromStringList(aMap.value(QStringLiteral("warnings")).toStringList())}});
            }
            const QString kindRaw = strArg("kind").trimmed().toLower();
            if (kindRaw == QStringLiteral("direct") || kindRaw == QStringLiteral("stereo")) {
                return c->fail(QStringLiteral("unsupported"), QStringLiteral("Direct OpenXR eye-buffer capture and stereo capture are unsupported on WiVRn/Monado. %1").arg(app->eyeBufferNote()));
            }
            if (kindRaw.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("kind or id is required."));
            SourceSettings src;
            QString windowId;
            QString windowClass;
            int pid = 0;
            int width = 0;
            int height = 0;
            const QVariantList sources = app->vrSources();
            auto findSourceByWindow = [&sources](const QString &wid, const QStringList &kinds) {
                for (const QVariant &v : sources) {
                    const QVariantMap m = v.toMap();
                    if (m.value(QStringLiteral("window_id")).toString() == wid
                        && kinds.contains(m.value(QStringLiteral("kind")).toString()))
                        return m;
                }
                return QVariantMap{};
            };
            if (kindRaw == QStringLiteral("mirror") || kindRaw == QStringLiteral("vr_mirror")
                || kindRaw == QStringLiteral("vr")) {
                src.kind = CaptureKind::VrMirror;
                src.label = strArg("label");
                const QString wid = strArg("window_id");
                if (!wid.isEmpty()) {
                    const QVariantMap m = findSourceByWindow(wid, {QStringLiteral("mirror"), QStringLiteral("window")});
                    if (m.isEmpty())
                        return c->fail(QStringLiteral("source_unavailable"), QStringLiteral("Mirror window is not available: %1").arg(wid));
                    windowId = wid;
                    windowClass = m.value(QStringLiteral("class")).toString();
                    pid = m.value(QStringLiteral("pid")).toInt();
                    width = m.value(QStringLiteral("width")).toInt();
                    height = m.value(QStringLiteral("height")).toInt();
                    if (src.label.isEmpty())
                        src.label = m.value(QStringLiteral("caption")).toString();
                    if (src.label.isEmpty())
                        src.label = m.value(QStringLiteral("name")).toString();
                } else {
                    // Use the suggested detected mirror only when the user did not pin one.
                    for (const QVariant &v : sources) {
                        const QVariantMap m = v.toMap();
                        if (m.value(QStringLiteral("suggested")).toBool() && m.value(QStringLiteral("kind")).toString() == QStringLiteral("mirror")) {
                            windowId = m.value(QStringLiteral("window_id")).toString();
                            windowClass = m.value(QStringLiteral("class")).toString();
                            pid = m.value(QStringLiteral("pid")).toInt();
                            width = m.value(QStringLiteral("width")).toInt();
                            height = m.value(QStringLiteral("height")).toInt();
                            if (src.label.isEmpty())
                                src.label = m.value(QStringLiteral("caption")).toString();
                            break;
                        }
                    }
                }
                if (src.label.isEmpty())
                    src.label = QStringLiteral("VR mirror window");
            } else if (kindRaw == QStringLiteral("window")) {
                const QString wid = strArg("window_id");
                if (wid.isEmpty())
                    return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("window_id is required for kind=window. Use list_vr_sources to find window ids."));
                const QVariantMap m = findSourceByWindow(wid, {QStringLiteral("mirror"), QStringLiteral("window")});
                if (m.isEmpty())
                    return c->fail(QStringLiteral("source_unavailable"), QStringLiteral("Window is not available: %1").arg(wid));
                src.kind = CaptureKind::Window;
                src.label = strArg("label").isEmpty() ? m.value(QStringLiteral("caption")).toString() : strArg("label");
                windowId = wid;
                windowClass = m.value(QStringLiteral("class")).toString();
                pid = m.value(QStringLiteral("pid")).toInt();
                width = m.value(QStringLiteral("width")).toInt();
                height = m.value(QStringLiteral("height")).toInt();
            } else if (kindRaw == QStringLiteral("monitor") || kindRaw == QStringLiteral("desktop")) {
                src.kind = CaptureKind::Desktop;
                src.label = strArg("label");
                if (src.label.isEmpty()) {
                    for (const QVariant &v : sources) {
                        const QVariantMap m = v.toMap();
                        if (m.value(QStringLiteral("kind")).toString() == QStringLiteral("monitor")) {
                            src.label = m.value(QStringLiteral("name")).toString();
                            width = m.value(QStringLiteral("width")).toInt();
                            height = m.value(QStringLiteral("height")).toInt();
                            break;
                        }
                    }
                }
                if (src.label.isEmpty())
                    src.label = QStringLiteral("Entire desktop");
            } else if (kindRaw == QStringLiteral("test") || kindRaw == QStringLiteral("test_pattern")) {
                src.kind = CaptureKind::TestPattern;
                src.label = QStringLiteral("Test pattern");
            } else if (kindRaw == QStringLiteral("pipewire") || kindRaw == QStringLiteral("pipewire_node")) {
                src.kind = CaptureKind::PipeWireNode;
                src.pipewireNode = strArg("node");
                src.label = strArg("label").isEmpty() ? QStringLiteral("PipeWire node %1").arg(src.pipewireNode) : strArg("label");
            } else {
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("Unsupported capture source kind: %1").arg(kindRaw));
            }
            QString error;
            if (!app->setVrSource(src, windowId, windowClass, pid, width, height, &error, true)) {
                const QString code = (src.kind == CaptureKind::VrMirror || src.kind == CaptureKind::Window)
                    ? QStringLiteral("source_unavailable") : QStringLiteral("invalid_argument");
                return c->fail(code, error.isEmpty() ? QStringLiteral("VR capture source was not applied.") : error);
            }
            const AppSettings s2 = settings();
            const QVariantMap aMap = app->vrSourceAssessment(s2.vr.mirror, s2.vr.video);
            return c->ok(QJsonObject{
                {QStringLiteral("selected"), true},
                {QStringLiteral("source"), c->sourceJson(s2.vr.mirror)},
                {QStringLiteral("selected_source"), QJsonObject::fromVariantMap(app->vrStatusMap().value(QStringLiteral("selected_source")).toMap())},
                {QStringLiteral("assessment"), QJsonObject::fromVariantMap(aMap)},
                {QStringLiteral("warnings"), QJsonArray::fromStringList(aMap.value(QStringLiteral("warnings")).toStringList())}});
        }
        if (name == QLatin1String("set_vr_capture_settings")) {
            AppSettings s = settings();
            if (a.contains(QStringLiteral("capture_mode"))) {
                const QString mode = strArg("capture_mode").trimmed().toLower();
                if (mode == QStringLiteral("direct") || mode == QStringLiteral("stereo"))
                    return c->fail(QStringLiteral("unsupported"), QStringLiteral("Direct OpenXR eye-buffer capture and stereo capture are unsupported on WiVRn/Monado. %1").arg(app->eyeBufferNote()));
                if (mode != QStringLiteral("mirror"))
                    return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("capture_mode must be mirror (direct and stereo are unsupported)."));
                s.vr.captureMode = QStringLiteral("mirror");
            }
            if (a.contains(QStringLiteral("stop_on_session_end")))
                s.vr.stopOnSessionEnd = boolArg("stop_on_session_end");
            if (a.contains(QStringLiteral("auto_recover_capture")))
                s.vr.autoRecoverCapture = boolArg("auto_recover_capture");
            QString error;
            if (!c->applyVideoPatch(s.vr.video, videoOnly(a), &error))
                return c->fail(QStringLiteral("invalid_argument"), error);
            const bool validateSource = s.vr.enabled || s.vr.sourceConfigured;
            if (validateSource) {
                const QVariantMap aMap = app->vrSourceAssessment(s.vr.mirror, s.vr.video);
                if (!aMap.value(QStringLiteral("available")).toBool()) {
                    const QString why = aMap.value(QStringLiteral("reason")).toString();
                    return c->fail(QStringLiteral("source_unavailable"),
                                   why.isEmpty() ? QStringLiteral("The selected VR capture source is not available.") : why);
                }
            }
            apply(s);
            const VrSettings &vr = app->appSettings().vr;
            const QVariantMap aMap = app->vrSourceAssessment(vr.mirror, vr.video);
            QJsonObject o{
                {QStringLiteral("saved"), true},
                {QStringLiteral("video"), c->videoJson(vr.video)},
                {QStringLiteral("capture_mode"), vr.captureMode},
                {QStringLiteral("stop_on_session_end"), vr.stopOnSessionEnd},
                {QStringLiteral("auto_recover_capture"), vr.autoRecoverCapture},
                {QStringLiteral("assessment"), QJsonObject::fromVariantMap(aMap)},
                {QStringLiteral("warnings"), QJsonArray::fromStringList(aMap.value(QStringLiteral("warnings")).toStringList())},
                {QStringLiteral("capture"), QJsonObject::fromVariantMap(app->vrCaptureInfoMap())}};
            if (!validateSource)
                o.insert(QStringLiteral("note"), QStringLiteral("VR mode is off and no source is configured; settings are saved and source availability is checked when VR capture starts."));
            return c->ok(o);
        }
        if (name == QLatin1String("start_vr_capture")) {
            const bool wantRec = boolArg("start_recording");
            const bool wantStream = boolArg("start_streaming");
            if (wantStream && !app->isStreaming()) {
                const AppSettings st = settings();
                const QString url = StreamSupport::serverUrlFor(st.stream);
                if (!url.isEmpty() && !st.stream.streamKey.isEmpty()) {
                    const Result approved = requireStreamStartApproval();
                    if (!approved.ok)
                        return approved;
                }
            }
            app->startVrCapture();
            const bool captureAccepted = app->previewActive() || app->isBusy() || app->isRecording() || app->isStreaming();
            if (!captureAccepted) {
                const AppSettings snap = settings();
                const QVariantMap aMap = app->vrSourceAssessment(snap.vr.mirror, snap.vr.video);
                QString why = app->message();
                if (why.isEmpty()) why = aMap.value(QStringLiteral("reason")).toString();
                if (why.isEmpty()) why = QStringLiteral("VR capture could not start.");
                return c->fail(QStringLiteral("source_unavailable"), why);
            }
            if (wantRec && !app->isRecording())
                app->startRecording();
            if (wantStream && !app->isStreaming())
                app->startStreaming();
            const QVariantMap info = app->vrCaptureInfoMap();
            return c->ok(QJsonObject{
                {QStringLiteral("started"), true},
                {QStringLiteral("recording"), app->isRecording()},
                {QStringLiteral("streaming"), app->isStreaming()},
                {QStringLiteral("recording_requested"), wantRec},
                {QStringLiteral("streaming_requested"), wantStream},
                {QStringLiteral("starting"), app->isBusy()},
                {QStringLiteral("preview_active"), app->previewActive()},
                {QStringLiteral("capture"), QJsonObject::fromVariantMap(info)},
                {QStringLiteral("warnings"), QJsonArray::fromStringList(info.value(QStringLiteral("warnings")).toStringList())}});
        }
        if (name == QLatin1String("stop_vr_capture")) {
            const bool stopRec = boolArg("stop_recording");
            const bool stopStream = boolArg("stop_streaming");
            if (app->isRecording() || app->isStreaming()) {
                if (!stopRec && !stopStream)
                    return c->fail(QStringLiteral("conflict"), QStringLiteral("Stop VR recording and streaming before stopping VR capture, or pass stop_recording and stop_streaming."));
                if (stopRec)
                    app->stopVrRecording();
                if (stopStream)
                    app->stopVrStreaming();
                QTimer::singleShot(250, app, [app]() {
                    if (!app->isRecording() && !app->isStreaming())
                        app->stopVrCapture();
                });
            } else {
                app->stopVrCapture();
            }
            return c->ok(QJsonObject{
                {QStringLiteral("stopped"), true},
                {QStringLiteral("recording"), app->isRecording()},
                {QStringLiteral("streaming"), app->isStreaming()},
                {QStringLiteral("preview_active"), app->previewActive()},
                {QStringLiteral("capture"), QJsonObject::fromVariantMap(app->vrCaptureInfoMap())}});
        }
        if (name == QLatin1String("create_vr_profile")) {
            const QString cleanName = strArg("name").trimmed();
            if (cleanName.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("name is required."));
            if (findVrProfile({}, cleanName) != nullptr)
                return c->fail(QStringLiteral("conflict"), QStringLiteral("Built-in VR profile names are reserved. Choose a new name."));
            if (a.contains(QStringLiteral("capture_mode"))) {
                const QString mode = strArg("capture_mode").trimmed().toLower();
                if (mode == QStringLiteral("direct") || mode == QStringLiteral("stereo"))
                    return c->fail(QStringLiteral("unsupported"), QStringLiteral("Direct OpenXR eye-buffer and stereo capture are unsupported on WiVRn/Monado. Profiles use mirror capture."));
                if (mode != QStringLiteral("mirror"))
                    return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("capture_mode must be mirror."));
            }
            AppSettings s = settings();
            for (const VrProfile &p : s.vr.profiles) {
                if (p.name.compare(cleanName, Qt::CaseInsensitive) == 0)
                    return c->fail(QStringLiteral("conflict"), QStringLiteral("A user VR profile with this name already exists: %1").arg(cleanName));
            }
            VrProfile p;
            const QString base = QStringLiteral("vr-custom-") + vrSlug(cleanName);
            QString id = base;
            int n = 2;
            while (findVrProfile(s.vr.profiles, id) != nullptr || findVrProfile({}, id) != nullptr) {
                id = base + QLatin1Char('-') + QString::number(n);
                ++n;
            }
            p.id = id;
            p.name = cleanName;
            p.note = QStringLiteral("Created by MCP.");
            p.application = strArg("application").trimmed();
            p.captureMode = QStringLiteral("mirror");
            p.builtin = false;
            p.video = s.vr.video;
            QString error;
            if (!c->applyVideoPatch(p.video, videoOnly(a), &error))
                return c->fail(QStringLiteral("invalid_argument"), error);
            p.source = s.vr.mirror;
            p.hasSource = false;
            if (a.contains(QStringLiteral("source_kind"))) {
                const QString sk = strArg("source_kind").trimmed().toLower();
                if (sk == QStringLiteral("vr_mirror") || sk == QStringLiteral("mirror") || sk == QStringLiteral("vr")) {
                    p.source.kind = CaptureKind::VrMirror;
                    p.source.label = strArg("source_label").isEmpty() ? QStringLiteral("VR mirror window") : strArg("source_label");
                } else if (sk == QStringLiteral("desktop") || sk == QStringLiteral("monitor")) {
                    p.source.kind = CaptureKind::Desktop;
                    p.source.label = strArg("source_label").isEmpty() ? QStringLiteral("Entire desktop") : strArg("source_label");
                } else if (sk == QStringLiteral("test_pattern") || sk == QStringLiteral("test")) {
                    p.source.kind = CaptureKind::TestPattern;
                    p.source.label = QStringLiteral("Test pattern");
                } else {
                    return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("source_kind must be vr_mirror, desktop or test_pattern."));
                }
                p.source.restoreToken.clear();
                p.source.pipewireNode.clear();
                p.hasSource = true;
            }
            s.vr.profiles.append(p);
            apply(s);
            QJsonObject out;
            for (const QVariant &v : app->vrProfiles()) {
                const QJsonObject pj = QJsonObject::fromVariantMap(v.toMap());
                if (pj.value(QStringLiteral("id")).toString() == p.id) {
                    out = pj;
                    break;
                }
            }
            return c->ok(QJsonObject{{QStringLiteral("created"), true},
                                     {QStringLiteral("profile"), out}});
        }
        if (name == QLatin1String("update_vr_profile")) {
            const QString key = strArg("id").trimmed();
            if (key.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("id is required."));
            AppSettings s = settings();
            int index = -1;
            for (int i = 0; i < s.vr.profiles.size(); ++i) {
                if (s.vr.profiles[i].id.compare(key, Qt::CaseInsensitive) == 0
                    || s.vr.profiles[i].name.compare(key, Qt::CaseInsensitive) == 0) {
                    index = i;
                    break;
                }
            }
            if (index < 0) {
                if (findVrProfile({}, key) != nullptr)
                    return c->fail(QStringLiteral("conflict"), QStringLiteral("Built-in VR profiles are read-only. Create a user profile instead."));
                return c->fail(QStringLiteral("not_found"), QStringLiteral("User VR profile was not found: %1").arg(key));
            }
            VrProfile p = s.vr.profiles[index];
            if (a.contains(QStringLiteral("name"))) {
                const QString newName = strArg("name").trimmed();
                if (newName.isEmpty())
                    return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("name cannot be empty."));
                if (findVrProfile({}, newName) != nullptr)
                    return c->fail(QStringLiteral("conflict"), QStringLiteral("Built-in VR profile names are reserved."));
                for (int i = 0; i < s.vr.profiles.size(); ++i) {
                    if (i != index && s.vr.profiles[i].name.compare(newName, Qt::CaseInsensitive) == 0)
                        return c->fail(QStringLiteral("conflict"), QStringLiteral("Another user VR profile already uses this name."));
                }
                p.name = newName;
            }
            if (a.contains(QStringLiteral("capture_mode"))) {
                const QString mode = strArg("capture_mode").trimmed().toLower();
                if (mode == QStringLiteral("direct") || mode == QStringLiteral("stereo"))
                    return c->fail(QStringLiteral("unsupported"), QStringLiteral("Direct OpenXR eye-buffer and stereo capture are unsupported on WiVRn/Monado. Profiles use mirror capture."));
                if (mode != QStringLiteral("mirror"))
                    return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("capture_mode must be mirror."));
                p.captureMode = QStringLiteral("mirror");
            }
            if (a.contains(QStringLiteral("application")))
                p.application = strArg("application").trimmed();
            QString error;
            if (!c->applyVideoPatch(p.video, videoOnly(a), &error))
                return c->fail(QStringLiteral("invalid_argument"), error);
            if (a.contains(QStringLiteral("source_kind"))) {
                const QString sk = strArg("source_kind").trimmed().toLower();
                if (sk == QStringLiteral("vr_mirror") || sk == QStringLiteral("mirror") || sk == QStringLiteral("vr")) {
                    p.source.kind = CaptureKind::VrMirror;
                    p.source.label = strArg("source_label").isEmpty() ? QStringLiteral("VR mirror window") : strArg("source_label");
                } else if (sk == QStringLiteral("desktop") || sk == QStringLiteral("monitor")) {
                    p.source.kind = CaptureKind::Desktop;
                    p.source.label = strArg("source_label").isEmpty() ? QStringLiteral("Entire desktop") : strArg("source_label");
                } else if (sk == QStringLiteral("test_pattern") || sk == QStringLiteral("test")) {
                    p.source.kind = CaptureKind::TestPattern;
                    p.source.label = QStringLiteral("Test pattern");
                } else {
                    return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("source_kind must be vr_mirror, desktop or test_pattern."));
                }
                p.source.restoreToken.clear();
                p.source.pipewireNode.clear();
                p.hasSource = true;
            } else if (a.contains(QStringLiteral("source_label"))) {
                p.source.label = strArg("source_label");
            }
            s.vr.profiles[index] = p;
            apply(s);
            QJsonObject out;
            for (const QVariant &v : app->vrProfiles()) {
                const QJsonObject pj = QJsonObject::fromVariantMap(v.toMap());
                if (pj.value(QStringLiteral("id")).toString() == p.id) {
                    out = pj;
                    break;
                }
            }
            return c->ok(QJsonObject{{QStringLiteral("updated"), true},
                                     {QStringLiteral("profile"), out}});
        }
        if (name == QLatin1String("delete_vr_profile")) {
            const QString key = strArg("id").trimmed();
            if (key.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("id is required."));
            QString error;
            if (!app->deleteVrProfile(key, &error)) {
                const bool builtin = error.contains(QStringLiteral("Built-in"));
                return c->fail(builtin ? QStringLiteral("conflict") : QStringLiteral("not_found"), error);
            }
            const AppSettings s = settings();
            return c->ok(QJsonObject{{QStringLiteral("deleted"), true},
                                     {QStringLiteral("id"), key},
                                     {QStringLiteral("active_profile_id"), s.vr.activeProfileId},
                                     {QStringLiteral("profiles"), QJsonArray::fromVariantList(app->vrProfiles())}});
        }
        if (name == QLatin1String("activate_vr_profile")) {
            const QString key = strArg("id").trimmed();
            if (key.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("id is required."));
            if (app->isRecording() || app->isStreaming())
                return c->fail(QStringLiteral("conflict"), QStringLiteral("Stop recording and streaming before switching VR profiles."));
            QString error;
            if (!app->activateVrProfile(key, &error)) {
                const bool unsupported = error.contains(QStringLiteral("unsupported"), Qt::CaseInsensitive);
                const bool missing = error.contains(QStringLiteral("not found"), Qt::CaseInsensitive);
                return c->fail(unsupported ? QStringLiteral("unsupported")
                                           : (missing ? QStringLiteral("not_found") : QStringLiteral("invalid_argument")),
                               error);
            }
            const AppSettings s = settings();
            const QVariantMap aMap = app->vrSourceAssessment(s.vr.mirror, s.vr.video);
            return c->ok(QJsonObject{{QStringLiteral("activated"), true},
                                     {QStringLiteral("active_profile_id"), s.vr.activeProfileId},
                                     {QStringLiteral("profile_name"), s.vr.profileName},
                                     {QStringLiteral("video"), c->videoJson(s.vr.video)},
                                     {QStringLiteral("assessment"), QJsonObject::fromVariantMap(aMap)},
                                     {QStringLiteral("warnings"), QJsonArray::fromStringList(aMap.value(QStringLiteral("warnings")).toStringList())}});
        }
        if (name == QLatin1String("set_vr_audio_settings")) {
            QString error;
            if (!app->applyVrAudioSettings(a.toVariantMap(), &error))
                return c->fail(QStringLiteral("invalid_argument"), error.isEmpty() ? QStringLiteral("VR audio settings were not applied.") : error);
            return c->ok(QJsonObject::fromVariantMap(app->vrAudioSettingsMap()));
        }

        // ---------------------------------------------------------- scenes/sources
        if (name == QLatin1String("list_sources") || name == QLatin1String("list_scenes")) {
            QJsonArray all;
            const QString active = c->m_store.value(QStringLiteral("active_scene")).toString();
            for (const QJsonValue &v : c->scenes()) {
                QJsonObject s = v.toObject();
                s.remove(QStringLiteral("token"));
                s.insert(QStringLiteral("active"),
                         s.value(QStringLiteral("name")).toString().compare(active, Qt::CaseInsensitive) == 0);
                all.append(s);
            }
            return c->ok(QJsonObject{{QStringLiteral("scenes"), all},
                                     {QStringLiteral("active_scene"), active}});
        }
        if (name == QLatin1String("add_source") || name == QLatin1String("add_scene")) {
            QJsonObject s;
            s.insert(QStringLiteral("name"), strArg("name"));
            s.insert(QStringLiteral("kind"), strArg("kind"));
            s.insert(QStringLiteral("label"), strArg("label"));
            s.insert(QStringLiteral("node"), strArg("node"));
            s.insert(QStringLiteral("token"), strArg("token"));
            s.insert(QStringLiteral("enabled"), true);
            QString error;
            if (!c->putScene(s, {}, &error))
                return c->fail(QStringLiteral("invalid_argument"), error);
            return c->ok(QJsonObject{{QStringLiteral("added"), strArg("name")}});
        }
        if (name == QLatin1String("remove_source") || name == QLatin1String("remove_scene")) {
            QString error;
            if (!c->removeScene(strArg("name"), &error))
                return c->fail(QStringLiteral("invalid_argument"), error);
            return c->ok(QJsonObject{{QStringLiteral("removed"), strArg("name")}});
        }
        if (name == QLatin1String("update_source") || name == QLatin1String("update_scene")) {
            const QString oldName = strArg("name");
            const QJsonObject existing = c->scene(oldName);
            if (existing.isEmpty())
                return c->fail(QStringLiteral("not_found"), QStringLiteral("Scene not found: %1").arg(oldName));
            QJsonObject s = existing;
            if (a.contains(QStringLiteral("new_name"))) s.insert(QStringLiteral("name"), strArg("new_name"));
            if (a.contains(QStringLiteral("kind"))) s.insert(QStringLiteral("kind"), strArg("kind"));
            if (a.contains(QStringLiteral("node"))) s.insert(QStringLiteral("node"), strArg("node"));
            if (a.contains(QStringLiteral("label"))) s.insert(QStringLiteral("label"), strArg("label"));
            if (a.contains(QStringLiteral("token"))) s.insert(QStringLiteral("token"), strArg("token"));
            QString error;
            if (!c->putScene(s, oldName, &error))
                return c->fail(QStringLiteral("invalid_argument"), error);
            return c->ok(QJsonObject{{QStringLiteral("updated"), true}});
        }
        if (name == QLatin1String("set_source_enabled") || name == QLatin1String("set_scene_enabled")) {
            const QJsonObject existing = c->scene(strArg("name"));
            if (existing.isEmpty())
                return c->fail(QStringLiteral("not_found"), QStringLiteral("Scene not found: %1").arg(strArg("name")));
            QJsonObject s = existing;
            s.insert(QStringLiteral("enabled"), boolArg("enabled", s.value(QStringLiteral("enabled")).toBool(true)));
            QString error;
            if (!c->putScene(s, strArg("name"), &error))
                return c->fail(QStringLiteral("invalid_argument"), error);
            return c->ok(QJsonObject{{QStringLiteral("enabled"), s.value(QStringLiteral("enabled"))}});
        }
        if (name == QLatin1String("set_active_scene")) {
            if (app->isRecording() || app->isStreaming())
                return c->fail(QStringLiteral("conflict"), QStringLiteral("Stop recording and streaming before switching scenes."));
            QString error;
            if (!c->activateScene(strArg("name"), &error))
                return c->fail(QStringLiteral("invalid_argument"), error);
            return c->ok(QJsonObject{{QStringLiteral("active_scene"), strArg("name")},
                                     {QStringLiteral("source"), c->sourceJson(app->appSettings().recordingSource)},
                                     {QStringLiteral("note"), QStringLiteral("The source is selected. Start recording to open the capture.")}});
        }

        // ---------------------------------------- Phase 7 unified profiles/games
        auto profileIdent = [&a, &strArg]() {
            QString ident = strArg("id");
            if (ident.trimmed().isEmpty()) ident = strArg("name");
            if (ident.trimmed().isEmpty()) ident = strArg("profile_id");
            if (ident.trimmed().isEmpty() && a.value(QStringLiteral("profile")).isString())
                ident = a.value(QStringLiteral("profile")).toString();
            return ident.trimmed();
        };
        auto profileErrorCode = [](const QString &error) {
            if (error.contains(QStringLiteral("already exists"), Qt::CaseInsensitive)
                || error.contains(QStringLiteral("built-in"), Qt::CaseInsensitive))
                return QStringLiteral("conflict");
            if (error.contains(QStringLiteral("not found"), Qt::CaseInsensitive)
                || error.contains(QStringLiteral("cannot be edited"), Qt::CaseInsensitive)
                || error.contains(QStringLiteral("cannot be deleted"), Qt::CaseInsensitive))
                return QStringLiteral("not_found");
            if (error.startsWith(QStringLiteral("Stop ")))
                return QStringLiteral("conflict");
            return QStringLiteral("invalid_argument");
        };
        if (name == QLatin1String("list_profiles")) {
            QJsonArray profiles;
            for (const QVariant &v : app->unifiedProfiles()) {
                QJsonObject o = QJsonObject::fromVariantMap(v.toMap());
                o.insert(QStringLiteral("name"), o.value(QStringLiteral("name")).toString());
                o.insert(QStringLiteral("description"), o.value(QStringLiteral("note")).toString());
                o.insert(QStringLiteral("builtin"), o.value(QStringLiteral("builtin")).toBool());
                profiles.append(o);
            }
            const QString activeId = app->activeProfileId();
            const QJsonObject activeInfo = activeId.isEmpty()
                ? QJsonObject{}
                : QJsonObject::fromVariantMap(app->unifiedProfileInfo(activeId));
            return c->ok(QJsonObject{
                {QStringLiteral("profiles"), profiles},
                {QStringLiteral("active_profile"), activeId.isEmpty() ? QJsonValue(QJsonValue::Null)
                                                                       : QJsonValue(app->activeProfileName())},
                {QStringLiteral("active_profile_id"), activeId},
                {QStringLiteral("active_profile_info"), activeInfo},
                {QStringLiteral("default_profile_id"), settings().defaultProfileId},
                {QStringLiteral("auto_profile_switching"), app->autoProfileSwitching()},
                {QStringLiteral("categories"), [&profiles]() {
                     QStringList cats;
                     for (const QJsonValue &v : profiles) {
                         const QString cat = v.toObject().value(QStringLiteral("category")).toString();
                         if (!cat.isEmpty() && !cats.contains(cat)) cats << cat;
                     }
                     cats.sort();
                     return QJsonArray::fromStringList(cats);
                 }()}});
        }
        if (name == QLatin1String("get_profile") || name == QLatin1String("export_profile")) {
            const QString ident = profileIdent();
            const QVariantMap info = app->unifiedProfileInfo(ident);
            if (info.isEmpty())
                return c->fail(QStringLiteral("not_found"), QStringLiteral("Profile not found: %1").arg(ident));
            QJsonObject o = QJsonObject::fromVariantMap(info);
            o.insert(QStringLiteral("description"), o.value(QStringLiteral("note")).toString());
            if (name == QLatin1String("export_profile")) {
                QString error;
                const QString json = app->exportUnifiedProfileJson(ident, &error);
                if (json.isEmpty())
                    return c->fail(QStringLiteral("not_found"), error);
                const QJsonObject wrapper = QJsonDocument::fromJson(json.toUtf8()).object();
                o.insert(QStringLiteral("format"), QStringLiteral("nebula-profile"));
                o.insert(QStringLiteral("version"), 1);
                o.insert(QStringLiteral("exported_at"), wrapper.value(QStringLiteral("exported_at")));
                o.insert(QStringLiteral("profile"), wrapper.value(QStringLiteral("profile")));
                o.insert(QStringLiteral("profile_json"), json);
                o.insert(QStringLiteral("secrets_omitted"), true);
                o.insert(QStringLiteral("key_ignored"), true);
                // Compatibility: earlier clients expect a redacted AppSettings snapshot here.
                o.insert(QStringLiteral("settings"), withoutStreamKey(app->appSettings().toJson()));
            }
            return c->ok(o);
        }
        if (name == QLatin1String("create_profile")) {
            const QString n = strArg("name").trimmed();
            QString error;
            const QString note = a.contains(QStringLiteral("note")) ? strArg("note") : strArg("description");
            if (!app->createUnifiedProfile(n, strArg("type"), strArg("category"), note,
                                           strArg("base_profile"), &error))
                return c->fail(profileErrorCode(error), error.isEmpty() ? QStringLiteral("Profile was not created.") : error);
            return c->ok(QJsonObject{{QStringLiteral("saved"), true},
                                     {QStringLiteral("created"), true},
                                     {QStringLiteral("profile"), QJsonObject::fromVariantMap(app->unifiedProfileInfo(n))}});
        }
        if (name == QLatin1String("update_profile")) {
            const QString ident = profileIdent();
            if (app->unifiedProfileInfo(ident).isEmpty())
                return c->fail(QStringLiteral("not_found"), QStringLiteral("Profile not found: %1").arg(ident));
            QVariantMap patch;
            if (a.contains(QStringLiteral("new_name"))) patch[QStringLiteral("name")] = strArg("new_name");
            if (a.contains(QStringLiteral("name")) && a.contains(QStringLiteral("id"))) patch[QStringLiteral("name")] = strArg("name");
            if (a.contains(QStringLiteral("type"))) patch[QStringLiteral("type")] = strArg("type");
            if (a.contains(QStringLiteral("category"))) patch[QStringLiteral("category")] = strArg("category");
            if (a.contains(QStringLiteral("note"))) patch[QStringLiteral("note")] = strArg("note");
            if (a.contains(QStringLiteral("description"))) patch[QStringLiteral("note")] = strArg("description");
            const bool hasFromCurrent = a.contains(QStringLiteral("from_current"));
            patch[QStringLiteral("from_current")] = hasFromCurrent ? boolArg("from_current") : true;
            QString error;
            if (!app->updateUnifiedProfile(ident, patch, &error))
                return c->fail(profileErrorCode(error), error);
            const QString updated = patch.contains(QStringLiteral("name"))
                ? patch.value(QStringLiteral("name")).toString() : ident;
            return c->ok(QJsonObject{{QStringLiteral("saved"), true},
                                     {QStringLiteral("updated"), true},
                                     {QStringLiteral("profile"), QJsonObject::fromVariantMap(app->unifiedProfileInfo(updated))}});
        }
        if (name == QLatin1String("duplicate_profile")) {
            const QString ident = profileIdent();
            const QString newName = strArg("new_name").trimmed();
            QString error;
            if (!app->duplicateUnifiedProfile(ident, newName, &error))
                return c->fail(profileErrorCode(error), error);
            return c->ok(QJsonObject{{QStringLiteral("duplicated"), true},
                                     {QStringLiteral("profile"), QJsonObject::fromVariantMap(app->unifiedProfileInfo(newName))}});
        }
        if (name == QLatin1String("set_default_profile")) {
            const QString ident = profileIdent();
            if (ident.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("A profile id or name is required."));
            QString error;
            if (!app->setDefaultUnifiedProfile(ident, &error))
                return c->fail(profileErrorCode(error), error);
            const QVariantMap info = app->unifiedProfileInfo(ident);
            return c->ok(QJsonObject{{QStringLiteral("default_profile_id"), settings().defaultProfileId},
                                     {QStringLiteral("profile"), QJsonObject::fromVariantMap(info)}});
        }
        if (name == QLatin1String("delete_profile")) {
            const QString ident = profileIdent();
            const QVariantMap info = app->unifiedProfileInfo(ident);
            if (info.isEmpty())
                return c->fail(QStringLiteral("not_found"), QStringLiteral("Profile not found: %1").arg(ident));
            const QString profileName = info.value(QStringLiteral("name")).toString();
            QString error;
            if (!app->deleteUnifiedProfile(ident, &error))
                return c->fail(profileErrorCode(error), error);
            return c->ok(QJsonObject{{QStringLiteral("deleted"), profileName},
                                     {QStringLiteral("deleted_id"), info.value(QStringLiteral("id")).toString()}});
        }
        if (name == QLatin1String("activate_profile")) {
            const QString ident = profileIdent();
            const QVariantMap info = app->unifiedProfileInfo(ident);
            if (info.isEmpty())
                return c->fail(QStringLiteral("not_found"), QStringLiteral("Profile not found: %1").arg(ident));
            const QString profileDir = info.value(QStringLiteral("recording")).toMap()
                                           .value(QStringLiteral("destination")).toString();
            if (!profileDir.isEmpty() && profileDir != QLatin1String("Current recordings folder")
                && QDir::cleanPath(profileDir) != QDir::cleanPath(app->recordingsDir())) {
                if (c->m_permission != Permission::Full)
                    return c->fail(QStringLiteral("permission_denied"),
                                   QStringLiteral("Activating a profile that changes the recordings folder needs full MCP permission and user approval."));
                const Control::ApprovalResult approval = c->requireSensitiveApproval(
                    QStringLiteral("change_recording_directory"),
                    QJsonObject{{QStringLiteral("directory"), profileDir}});
                if (!approval.ok)
                    return c->fail(approval.code, approval.message);
            }
            QString error;
            if (!app->activateUnifiedProfile(ident, &error))
                return c->fail(profileErrorCode(error), error);
            return c->ok(QJsonObject{{QStringLiteral("active_profile"), info.value(QStringLiteral("name")).toString()},
                                     {QStringLiteral("active_profile_id"), info.value(QStringLiteral("id")).toString()},
                                     {QStringLiteral("profile"), QJsonObject::fromVariantMap(app->unifiedProfileInfo(ident))},
                                     {QStringLiteral("settings"), c->readResource(QStringLiteral("recorder://settings"))}});
        }
        if (name == QLatin1String("import_profile")) {
            QJsonObject obj;
            if (a.value(QStringLiteral("profile")).isObject())
                obj = a.value(QStringLiteral("profile")).toObject();
            else if (a.value(QStringLiteral("profile")).isString())
                obj = QJsonDocument::fromJson(a.value(QStringLiteral("profile")).toString().toUtf8()).object();
            else if (a.value(QStringLiteral("profile_json")).isString())
                obj = QJsonDocument::fromJson(a.value(QStringLiteral("profile_json")).toString().toUtf8()).object();
            if (obj.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("profile must be a JSON object or profile_json must be valid JSON."));
            const bool overwrite = boolArg("overwrite", false) || boolArg("confirm", false);
            QString error;
            QString importedId;
            bool replaced = false;
            QJsonObject legacySettings;
            if (obj.value(QStringLiteral("stream")).isObject())
                legacySettings = obj;
            else if (obj.contains(QStringLiteral("settings")) && obj.value(QStringLiteral("settings")).isObject()
                     && obj.value(QStringLiteral("settings")).toObject().value(QStringLiteral("stream")).isObject())
                legacySettings = obj.value(QStringLiteral("settings")).toObject();
            const bool legacyShape = !legacySettings.isEmpty() && !obj.contains(QStringLiteral("format"));
            if (legacyShape) {
                const QString n = strArg("name").trimmed();
                if (n.isEmpty())
                    return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("A profile name is required for legacy imports."));
                AppSettings imported = AppSettings::fromJson(legacySettings);
                imported.stream.streamKey.clear();
                for (StreamDestination &d : imported.stream.destinations)
                    d.streamKey.clear();
                if (!imported.isValid())
                    return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("The imported profile is not valid."));
                if (!app->importLegacyProfileSettings(imported, n, strArg("description"), overwrite,
                                                      &importedId, &replaced, &error))
                    return c->fail(profileErrorCode(error), error);
            } else {
                QJsonObject wrapper = obj;
                const QString nameOverride = strArg("name").trimmed();
                if (!nameOverride.isEmpty() && !obj.contains(QStringLiteral("profile")))
                    wrapper[QStringLiteral("name")] = nameOverride;
                const QString text = QString::fromUtf8(QJsonDocument(wrapper).toJson());
                if (!app->importUnifiedProfileJson(text, overwrite, &importedId, &replaced, &error))
                    return c->fail(profileErrorCode(error), error);
            }
            return c->ok(QJsonObject{{QStringLiteral("imported"), importedId},
                                     {QStringLiteral("imported_id"), importedId},
                                     {QStringLiteral("replaced"), replaced},
                                     {QStringLiteral("key_ignored"), true},
                                     {QStringLiteral("profile"), QJsonObject::fromVariantMap(app->unifiedProfileInfo(importedId))}});
        }
        if (name == QLatin1String("assign_profile_to_application")) {
            const QString profileId = profileIdent();
            const QString application = strArg("application").trimmed();
            const QString matchType = strArg("match_type").trimmed().isEmpty() ? QStringLiteral("name") : strArg("match_type");
            const QString pattern = a.contains(QStringLiteral("pattern")) ? strArg("pattern") : application;
            QString error;
            if (!app->assignProfileToApplication(profileId, application, matchType, pattern,
                                                 boolArg("auto_start_recording"), boolArg("auto_start_streaming"),
                                                 intArg("priority", 0), &error))
                return c->fail(profileErrorCode(error), error);
            return c->ok(QJsonObject{{QStringLiteral("assigned"), true},
                                     {QStringLiteral("application"), application},
                                     {QStringLiteral("profile"), QJsonObject::fromVariantMap(app->unifiedProfileInfo(profileId))},
                                     {QStringLiteral("game_profile"), QJsonObject::fromVariantMap(app->gameProfileForApplication(application))},
                                     {QStringLiteral("assignments"), QJsonArray::fromVariantList(app->gameProfileAssignments())}});
        }
        if (name == QLatin1String("remove_profile_assignment")) {
            const QString id = strArg("id").trimmed();
            if (id.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("An assignment id is required."));
            QString error;
            if (!app->removeGameProfileAssignment(id, &error))
                return c->fail(profileErrorCode(error), error);
            return c->ok(QJsonObject{{QStringLiteral("removed"), id},
                                     {QStringLiteral("assignments"), QJsonArray::fromVariantList(app->gameProfileAssignments())}});
        }
        if (name == QLatin1String("get_active_profile")) {
            const QString activeId = app->activeProfileId();
            QVariantMap info = activeId.isEmpty() ? QVariantMap{} : app->unifiedProfileInfo(activeId);
            QJsonObject o = QJsonObject::fromVariantMap(info);
            o.insert(QStringLiteral("active_profile"), activeId.isEmpty() ? QStringLiteral("Custom setup") : app->activeProfileName());
            o.insert(QStringLiteral("active_profile_id"), activeId);
            o.insert(QStringLiteral("default_profile_id"), settings().defaultProfileId);
            o.insert(QStringLiteral("active_game"), app->activeGameName());
            o.insert(QStringLiteral("auto_profile_switching"), app->autoProfileSwitching());
            return c->ok(o);
        }
        if (name == QLatin1String("list_running_applications")) {
            app->refreshRunningApplications(true);
            return c->ok(QJsonObject{{QStringLiteral("applications"), QJsonArray::fromVariantList(app->detectedApplications())},
                                     {QStringLiteral("count"), app->detectedApplications().size()}});
        }
        if (name == QLatin1String("list_detected_games")) {
            app->refreshRunningApplications(true);
            return c->ok(QJsonObject{{QStringLiteral("games"), QJsonArray::fromVariantList(app->detectedGames())},
                                     {QStringLiteral("count"), app->detectedGames().size()},
                                     {QStringLiteral("active_game"), app->activeGameName()}});
        }
        if (name == QLatin1String("get_game_profile")) {
            const QString application = strArg("application").trimmed();
            if (application.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("An application name is required."));
            const QVariantMap info = app->gameProfileForApplication(application);
            return c->ok(QJsonObject{{QStringLiteral("application"), application},
                                     {QStringLiteral("assigned"), !info.isEmpty()},
                                     {QStringLiteral("profile"), QJsonObject::fromVariantMap(info)}});
        }
        if (name == QLatin1String("set_game_profile")) {
            const QString application = strArg("application").trimmed();
            const QString profileId = profileIdent();
            QString error;
            bool ok = false;
            if (a.contains(QStringLiteral("pattern")) || a.contains(QStringLiteral("match_type"))) {
                ok = app->assignProfileToApplication(profileId, application,
                                                     strArg("match_type").trimmed().isEmpty() ? QStringLiteral("name") : strArg("match_type"),
                                                     a.contains(QStringLiteral("pattern")) ? strArg("pattern") : application,
                                                     false, false, 0, &error);
            } else {
                ok = app->setGameProfileAssignment(application, profileId, &error);
            }
            if (!ok)
                return c->fail(profileErrorCode(error), error);
            return c->ok(QJsonObject{{QStringLiteral("assigned"), true},
                                     {QStringLiteral("application"), application},
                                     {QStringLiteral("game_profile"), QJsonObject::fromVariantMap(app->gameProfileForApplication(application))}});
        }
        if (name == QLatin1String("get_auto_profile_switching")) {
            return c->ok(QJsonObject{{QStringLiteral("enabled"), app->autoProfileSwitching()},
                                     {QStringLiteral("auto_profile_switching"), app->autoProfileSwitching()},
                                     {QStringLiteral("active_game"), app->activeGameName()},
                                     {QStringLiteral("assignment_count"), settings().gameAssignments.size()},
                                     {QStringLiteral("assignments"), QJsonArray::fromVariantList(app->gameProfileAssignments())},
                                     {QStringLiteral("note"), QStringLiteral("Automatic switching never starts recording or streaming unless the assignment explicitly enables it, and never interrupts active outputs.")}});
        }
        if (name == QLatin1String("set_auto_profile_switching")) {
            if (!a.contains(QStringLiteral("enabled")) || !a.value(QStringLiteral("enabled")).isBool())
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("enabled must be a boolean."));
            app->setAutoProfileSwitchingEnabled(boolArg("enabled"));
            return c->ok(QJsonObject{{QStringLiteral("enabled"), app->autoProfileSwitching()},
                                     {QStringLiteral("auto_profile_switching"), app->autoProfileSwitching()},
                                     {QStringLiteral("active_profile"), app->activeProfileName()}});
        }

        // ------------------------------------------ Phase 7 performance/optimization
        if (name == QLatin1String("get_performance_status"))
            return c->ok(QJsonObject::fromVariantMap(app->performanceStatusMap()));
        if (name == QLatin1String("get_hardware_capabilities"))
            return c->ok(QJsonObject::fromVariantMap(app->hardwareCapabilities()));
        if (name == QLatin1String("get_gpu_statistics")) {
            const QJsonObject status = QJsonObject::fromVariantMap(app->performanceStatusMap());
            QJsonObject gpu = status.value(QStringLiteral("gpu")).toObject();
            const QJsonObject caps = QJsonObject::fromVariantMap(app->hardwareCapabilities());
            const QJsonObject gpuCaps = caps.value(QStringLiteral("gpu")).toObject();
            gpu.insert(QStringLiteral("name"), gpuCaps.value(QStringLiteral("model")));
            gpu.insert(QStringLiteral("driver"), gpuCaps.value(QStringLiteral("driver")));
            return c->ok(gpu);
        }
        if (name == QLatin1String("get_cpu_statistics")) {
            const QJsonObject status = QJsonObject::fromVariantMap(app->performanceStatusMap());
            QJsonObject cpu = status.value(QStringLiteral("cpu")).toObject();
            const QJsonObject caps = QJsonObject::fromVariantMap(app->hardwareCapabilities());
            const QJsonObject cpuCaps = caps.value(QStringLiteral("cpu")).toObject();
            for (auto it = cpuCaps.begin(); it != cpuCaps.end(); ++it)
                cpu.insert(it.key(), it.value());
            return c->ok(cpu);
        }
        if (name == QLatin1String("get_memory_statistics")) {
            const QJsonObject status = QJsonObject::fromVariantMap(app->performanceStatusMap());
            QJsonObject mem = status.value(QStringLiteral("memory")).toObject();
            const QJsonObject caps = QJsonObject::fromVariantMap(app->hardwareCapabilities());
            mem.insert(QStringLiteral("hardware_total_mb"), caps.value(QStringLiteral("memory_total_mb")));
            return c->ok(mem);
        }
        if (name == QLatin1String("get_recording_performance")) {
            const QJsonObject status = QJsonObject::fromVariantMap(app->performanceStatusMap());
            QJsonObject o = status.value(QStringLiteral("recording")).toObject();
            o.insert(QStringLiteral("capture"), status.value(QStringLiteral("capture")));
            o.insert(QStringLiteral("disk"), status.value(QStringLiteral("disk")));
            o.insert(QStringLiteral("audio"), status.value(QStringLiteral("audio")));
            return c->ok(o);
        }
        if (name == QLatin1String("get_streaming_performance")) {
            const QJsonObject status = QJsonObject::fromVariantMap(app->performanceStatusMap());
            return c->ok(status.value(QStringLiteral("streaming")).toObject());
        }
        if (name == QLatin1String("get_performance_recommendations")) {
            const QVariantList recs = app->performanceRecommendations();
            return c->ok(QJsonObject{{QStringLiteral("recommendations"), QJsonArray::fromVariantList(recs)},
                                     {QStringLiteral("count"), recs.size()},
                                     {QStringLiteral("healthy"), recs.isEmpty()},
                                     {QStringLiteral("timestamp"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate)}});
        }
        if (name == QLatin1String("analyze_performance"))
            return c->ok(QJsonObject::fromVariantMap(app->performanceAnalysisMap()));
        if (name == QLatin1String("get_optimization_settings"))
            return c->ok(QJsonObject::fromVariantMap(app->optimizationSettingsMap()));
        if (name == QLatin1String("set_optimization_settings")) {
            QVariantMap patch = a.toVariantMap();
            patch.remove(QStringLiteral("confirm"));
            QString error;
            if (!app->setOptimizationSettingsMap(patch, &error))
                return c->fail(QStringLiteral("invalid_argument"), error);
            return c->ok(QJsonObject::fromVariantMap(app->optimizationSettingsMap()));
        }
        if (name == QLatin1String("run_encoder_benchmark") || name == QLatin1String("run_capture_benchmark")
            || name == QLatin1String("run_output_benchmark") || name == QLatin1String("run_simultaneous_benchmark")) {
            const QString kind = name == QLatin1String("run_encoder_benchmark") ? QStringLiteral("encoder")
                               : name == QLatin1String("run_capture_benchmark") ? QStringLiteral("capture")
                               : name == QLatin1String("run_output_benchmark") ? QStringLiteral("output")
                               : QStringLiteral("simultaneous");
            QVariantMap options = a.toVariantMap();
            const double seconds = options.contains(QStringLiteral("seconds")) ? options.value(QStringLiteral("seconds")).toDouble() : 2.0;
            options.remove(QStringLiteral("seconds"));
            QString error;
            const QVariantMap result = app->runBenchmark(kind, seconds, options, &error);
            if (result.isEmpty()) {
                const QString code = error.startsWith(QStringLiteral("Stop ")) ? QStringLiteral("conflict")
                                   : (error.contains(QStringLiteral("already running")) ? QStringLiteral("busy")
                                                                                          : QStringLiteral("invalid_argument"));
                return c->fail(code, error.isEmpty() ? QStringLiteral("Benchmark did not run.") : error);
            }
            return c->ok(QJsonObject::fromVariantMap(result));
        }
        if (name == QLatin1String("get_benchmark_results")) {
            const QVariantMap comparison = app->benchmarkComparisonJson();
            return c->ok(QJsonObject{{QStringLiteral("results"), QJsonArray::fromVariantList(app->benchmarkResults())},
                                     {QStringLiteral("count"), app->benchmarkResults().size()},
                                     {QStringLiteral("running"), app->benchmarkRunning()},
                                     {QStringLiteral("comparison"), QJsonObject::fromVariantMap(comparison)},
                                     {QStringLiteral("disclaimer"), QStringLiteral("Benchmarks use a controlled test pattern and synthetic or silent audio. Real game, compositor, VR and network performance is not guaranteed.")}});
        }

        // ----------------------------------------------- Phase 7 diagnostics tools
        auto componentStatus = [&]() {
            const AppSettings s = settings();
            const QVariantMap st = app->performanceStatusMap();
            QJsonObject o;
            o.insert(QStringLiteral("capture"), QJsonObject{
                {QStringLiteral("source"), app->captureLabel()},
                {QStringLiteral("detail"), app->captureDetail()},
                {QStringLiteral("width"), app->captureWidth()},
                {QStringLiteral("height"), app->captureHeight()},
                {QStringLiteral("fps"), app->captureFps()},
                {QStringLiteral("running"), st.value(QStringLiteral("capture")).toMap().value(QStringLiteral("running")).toBool()},
                {QStringLiteral("ok"), st.value(QStringLiteral("capture")).toMap().value(QStringLiteral("running")).toBool() || !app->isRecording()}});
            o.insert(QStringLiteral("encoder"), QJsonObject{
                {QStringLiteral("summary"), app->engineSummary()},
                {QStringLiteral("caps_ready"), app->capsReady()},
                {QStringLiteral("recording_encoder"), app->recordingEncoder()},
                {QStringLiteral("streaming_encoder"), app->streamEncoder()},
                {QStringLiteral("hardware_available"), app->caps().value(QStringLiteral("h264")).toBool() || app->caps().value(QStringLiteral("hevc")).toBool()},
                {QStringLiteral("hardware_encoding_available"), app->hardwareCapabilities().value(QStringLiteral("hardware_encoding_available")).toBool()}});
            o.insert(QStringLiteral("audio"), QJsonObject{
                {QStringLiteral("channels"), app->audioChannelCount()},
                {QStringLiteral("default_input"), app->defaultInputDevice()},
                {QStringLiteral("default_output"), app->defaultOutputDevice()},
                {QStringLiteral("warning"), app->audioWarning()},
                {QStringLiteral("ok"), app->audioWarning().isEmpty()}});
            o.insert(QStringLiteral("recording"), QJsonObject{
                {QStringLiteral("active"), app->isRecording()},
                {QStringLiteral("file"), app->recordingProfileLabel()},
                {QStringLiteral("error"), app->recordingError()},
                {QStringLiteral("error_kind"), app->recordingErrorKind()},
                {QStringLiteral("recovery_count"), app->recoveryCount()},
                {QStringLiteral("ok"), app->recordingError().isEmpty()}});
            o.insert(QStringLiteral("streaming"), QJsonObject{
                {QStringLiteral("active"), app->isStreaming()},
                {QStringLiteral("state"), app->streamState()},
                {QStringLiteral("reconnecting"), app->streamReconnecting()},
                {QStringLiteral("error"), app->streamError()},
                {QStringLiteral("error_kind"), app->streamErrorKind()},
                {QStringLiteral("ok"), app->streamError().isEmpty()}});
            o.insert(QStringLiteral("vr"), QJsonObject{
                {QStringLiteral("active"), app->vrActive()},
                {QStringLiteral("runtime"), app->vrRuntime()},
                {QStringLiteral("status"), app->vrStatusText()},
                {QStringLiteral("ok"), true},
                {QStringLiteral("diagnostics"), QJsonObject::fromVariantMap(app->vrDiagnosticsMap())}});
            o.insert(QStringLiteral("overlay"), QJsonObject{
                {QStringLiteral("visible"), app->overlayVisible()},
                {QStringLiteral("enabled"), app->overlayEnabled()},
                {QStringLiteral("available"), app->overlayAvailable()},
                {QStringLiteral("backend"), app->overlayBackend()},
                {QStringLiteral("shortcut_backend"), app->shortcutBackend()},
                {QStringLiteral("ok"), app->overlayAvailable()}});
            o.insert(QStringLiteral("monitor"), QJsonObject{
                {QStringLiteral("gpu_available"), app->monitor()->gpuAvailable()},
                {QStringLiteral("gpu_source"), app->monitor()->gpu().source},
                {QStringLiteral("ok"), true}});
            o.insert(QStringLiteral("mcp"), QJsonObject{
                {QStringLiteral("permission"), permissionLabel(c->permission())},
                {QStringLiteral("trusted"), c->trusted()},
                {QStringLiteral("client"), c->m_clientName},
                {QStringLiteral("ok"), true}});
            o.insert(QStringLiteral("outputs"), QJsonObject::fromVariantMap(st.value(QStringLiteral("outputs")).toMap()));
            o.insert(QStringLiteral("recording_source"), QStringLiteral("%1").arg(int(s.recordingSource.kind)));
            return o;
        };
        auto runtimeInfo = [&]() {
            QJsonObject o;
            o.insert(QStringLiteral("version"), app->version());
            o.insert(QStringLiteral("hostname"), QSysInfo::machineHostName());
            o.insert(QStringLiteral("pid"), QCoreApplication::applicationPid());
            o.insert(QStringLiteral("qt_version"), QString::fromLatin1(qVersion()));
            o.insert(QStringLiteral("os"), QSysInfo::prettyProductName());
            o.insert(QStringLiteral("kernel"), QSysInfo::kernelType() + QStringLiteral(" ") + QSysInfo::kernelVersion());
            o.insert(QStringLiteral("architecture"), QSysInfo::currentCpuArchitecture());
            o.insert(QStringLiteral("platform"), QGuiApplication::platformName());
            o.insert(QStringLiteral("session_type"), qEnvironmentVariable("XDG_SESSION_TYPE"));
            o.insert(QStringLiteral("desktop"), qEnvironmentVariable("XDG_CURRENT_DESKTOP"));
            o.insert(QStringLiteral("application_dir"), QCoreApplication::applicationDirPath());
            o.insert(QStringLiteral("working_dir"), QDir::currentPath());
            o.insert(QStringLiteral("config_path"), c->m_storePath);
            o.insert(QStringLiteral("log_path"), app->general()->logPath());
            o.insert(QStringLiteral("recordings_dir"), app->recordingsDir());
            o.insert(QStringLiteral("headless"), app->isHeadless());
            qint64 rssKb = 0, threads = 0, uptimeSec = 0;
            QFile statusFile(QStringLiteral("/proc/self/status"));
            if (statusFile.open(QIODevice::ReadOnly)) {
                const QStringList lines = QString::fromUtf8(statusFile.readAll()).split(QLatin1Char('\n'));
                for (const QString &line : lines) {
                    if (line.startsWith(QStringLiteral("VmRSS:")))
                        rssKb = line.mid(6).trimmed().split(QLatin1Char(' ')).value(0).toLongLong();
                    else if (line.startsWith(QStringLiteral("Threads:")))
                        threads = line.mid(8).trimmed().toLongLong();
                }
            }
            QFile statFile(QStringLiteral("/proc/self/stat"));
            if (statFile.open(QIODevice::ReadOnly)) {
                const QString stat = QString::fromUtf8(statFile.readAll());
                const int close = stat.lastIndexOf(QLatin1Char(')'));
                const QStringList fields = stat.mid(close + 2).split(QLatin1Char(' '));
                const qint64 startTicks = fields.value(19).toLongLong();
                QFile up(QStringLiteral("/proc/uptime"));
                if (up.open(QIODevice::ReadOnly)) {
                    const double systemUp = up.readAll().split(' ').value(0).toDouble();
                    const double hz = 100.0;
                    uptimeSec = std::max<qint64>(0, qint64(systemUp - double(startTicks) / hz));
                }
            }
            o.insert(QStringLiteral("uptime_seconds"), double(uptimeSec));
            o.insert(QStringLiteral("process_rss_mb"), double(rssKb) / 1024.0);
            o.insert(QStringLiteral("threads"), double(threads));
            o.insert(QStringLiteral("cpu_cores"), QThread::idealThreadCount());
            o.insert(QStringLiteral("process"), QStringLiteral("nebula"));
            return o;
        };
        auto dependencyStatus = [&]() {
            auto exe = [](const QString &name) {
                const QString path = QStandardPaths::findExecutable(name);
                return QJsonObject{{QStringLiteral("available"), !path.isEmpty()},
                                   {QStringLiteral("path"), path},
                                   {QStringLiteral("note"), path.isEmpty() ? QStringLiteral("Executable not found in PATH") : QString()}};
            };
            QJsonObject deps;
            deps.insert(QStringLiteral("ffmpeg_libraries"), QJsonObject{
                {QStringLiteral("available"), app->capsReady()},
                {QStringLiteral("note"), app->engineSummary()},
                {QStringLiteral("encoders"), QJsonObject::fromVariantMap(app->encoderCapabilities())}});
            deps.insert(QStringLiteral("ffmpeg_cli"), exe(QStringLiteral("ffmpeg")));
            deps.insert(QStringLiteral("pipewire"), exe(QStringLiteral("pipewire")));
            deps.insert(QStringLiteral("wireplumber"), exe(QStringLiteral("wireplumber")));
            deps.insert(QStringLiteral("pw_cli"), exe(QStringLiteral("pw-cli")));
            deps.insert(QStringLiteral("nvidia_smi"), exe(QStringLiteral("nvidia-smi")));
            deps.insert(QStringLiteral("secret_tool"), exe(QStringLiteral("secret-tool")));
            const bool portal = QDBusConnection::sessionBus().interface()
                && QDBusConnection::sessionBus().interface()->isServiceRegistered(
                                                         QStringLiteral("org.freedesktop.portal.Desktop")).value();
            deps.insert(QStringLiteral("xdg_desktop_portal"), QJsonObject{
                {QStringLiteral("available"), portal},
                {QStringLiteral("note"), portal ? QStringLiteral("org.freedesktop.portal.Desktop is registered on the session bus")
                                                : QStringLiteral("Portal service not registered; desktop/window capture and global hotkeys may be limited")}});
            deps.insert(QStringLiteral("kde_wayland"), QJsonObject{
                {QStringLiteral("available"), qEnvironmentVariable("XDG_CURRENT_DESKTOP").contains(QStringLiteral("KDE"), Qt::CaseInsensitive)
                                              || QGuiApplication::platformName().contains(QStringLiteral("wayland"), Qt::CaseInsensitive)},
                {QStringLiteral("note"), QStringLiteral("Overlay and capture-exclusion integration is implemented for KDE Plasma Wayland; other desktops are reported as untested where applicable.")}});
            deps.insert(QStringLiteral("wivrn"), QJsonObject::fromVariantMap(app->vrWivrnMap()));
            deps.insert(QStringLiteral("openxr"), QJsonObject::fromVariantMap(app->vrOpenXrMap()));
            QJsonObject o;
            o.insert(QStringLiteral("dependencies"), deps);
            o.insert(QStringLiteral("checked_at"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate));
            o.insert(QStringLiteral("note"), QStringLiteral("Executable presence is checked in PATH; encoding uses linked FFmpeg libraries and PipeWire capture uses linked libpipewire. Missing executables are not claimed as available."));
            return o;
        };
        if (name == QLatin1String("get_component_status"))
            return c->ok(componentStatus());
        if (name == QLatin1String("get_runtime_information"))
            return c->ok(runtimeInfo());
        if (name == QLatin1String("get_dependency_status"))
            return c->ok(dependencyStatus());
        if (name == QLatin1String("reset_settings_section")) {
            const QString section = strArg("section").trimmed().toLower();
            if (section.isEmpty())
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("section is required."));
            if (!app->resetSettings(section))
                return c->fail(QStringLiteral("invalid_argument"), QStringLiteral("Settings section could not be reset: %1").arg(section));
            return c->ok(QJsonObject{{QStringLiteral("reset"), true},
                                     {QStringLiteral("section"), section},
                                     {QStringLiteral("settings"), c->readResource(QStringLiteral("recorder://settings"))}});
        }
        if (name == QLatin1String("reset_all_settings")) {
            if (!boolArg("confirm", false))
                return c->fail(QStringLiteral("confirmation_required"),
                               QStringLiteral("Resetting all settings needs explicit confirm=true after the user agrees."));
            if (!app->resetSettings(QStringLiteral("all")))
                return c->fail(QStringLiteral("conflict"), QStringLiteral("All settings could not be reset. Stop recording and streaming first."));
            return c->ok(QJsonObject{{QStringLiteral("reset"), true},
                                     {QStringLiteral("section"), QStringLiteral("all")},
                                     {QStringLiteral("note"), QStringLiteral("Streaming destinations/keys and the recordings folder were kept separate from ordinary settings.")},
                                     {QStringLiteral("settings"), c->readResource(QStringLiteral("recorder://settings"))}});
        }
        if (name == QLatin1String("get_application_diagnostics")) {
            QJsonObject o;
            o.insert(QStringLiteral("application"), status());
            o.insert(QStringLiteral("components"), componentStatus());
            o.insert(QStringLiteral("runtime"), runtimeInfo());
            o.insert(QStringLiteral("dependencies"), dependencyStatus());
            o.insert(QStringLiteral("errors"), c->errorsJson(20));
            o.insert(QStringLiteral("performance"), QJsonObject::fromVariantMap(app->performanceStatusMap()));
            return c->ok(o);
        }

        if (name == QLatin1String("show_overlay") || name == QLatin1String("hide_overlay")
            || name == QLatin1String("toggle_overlay") || name == QLatin1String("get_overlay_status")
            || name == QLatin1String("get_overlay_settings") || name == QLatin1String("set_overlay_settings")
            || name == QLatin1String("get_global_shortcuts") || name == QLatin1String("set_global_shortcut")
            || name == QLatin1String("reset_global_shortcut") || name == QLatin1String("get_overlay_monitor")
            || name == QLatin1String("set_overlay_monitor") || name == QLatin1String("list_displays")
            || name == QLatin1String("get_overlay_display") || name == QLatin1String("set_overlay_display")
            || name == QLatin1String("get_display_information") || name == QLatin1String("get_display_status")
            || name == QLatin1String("test_overlay_display") || name == QLatin1String("refresh_displays")) {
            QJsonObject rpcParams;
            for (auto it = a.begin(); it != a.end(); ++it)
                rpcParams.insert(it.key(), it.value());
            QJsonObject result;
            QString overlayError;
            // In-process IPC would block the same event loop that serves the
            // overlay bridge. Test-mode headless runs with NEBULA_TEST_OVERLAY_IPC
            // are answered directly; normal headless runs still report the
            // desktop app as unavailable when no external app owns the bridge.
            const bool direct = app->hasOverlayWindow()
                                || (app->isHeadless() && qEnvironmentVariableIsSet("NEBULA_TEST_OVERLAY_IPC"));
            if (direct)
                result = app->handleOverlayRpc(name, rpcParams, &overlayError);
            else
                result = overlayCall(name, rpcParams, &overlayError);
            const bool localRead = name.startsWith(QStringLiteral("get_"))
                                   || name == QLatin1String("list_displays")
                                   || name == QLatin1String("refresh_displays");
            if (!overlayError.isEmpty() && !direct && localRead) {
                overlayError.clear();
                result = app->handleOverlayRpc(name, rpcParams, &overlayError);
                result.insert(QStringLiteral("desktop_app_running"), false);
            } else if (overlayError.isEmpty()) {
                result.insert(QStringLiteral("desktop_app_running"), true);
            }
            if (!overlayError.isEmpty())
                return c->fail(QStringLiteral("overlay_unavailable"), overlayError);
            return c->ok(result);
        }

        if (name == QLatin1String("get_mcp_status")) {
            QJsonObject o = c->readResource(QStringLiteral("mcp://status"));
            o.insert(QStringLiteral("store"), c->m_storePath);
            o.insert(QStringLiteral("tools"), c->tools().size());
            // Two resources (mcp://clients and mcp://actions) are served by McpServer itself.
            o.insert(QStringLiteral("resources"), c->resources().size() + 2);
            o.insert(QStringLiteral("prompts"), c->prompts().size());
            o.insert(QStringLiteral("instructions"), c->instructions());
            return c->ok(o);
        }
        return c->fail(QStringLiteral("unknown_tool"), QStringLiteral("Unknown tool: %1").arg(name));
    }
};

QList<Control::Tool> Control::tools() const
{
    return ControlTools::tools();
}

Control::Result Control::invoke(const QString &name, const QJsonObject &args)
{
    const QList<Tool> all = tools();
    const Tool *found = nullptr;
    for (const Tool &t : all) {
        if (t.name == name) {
            found = &t;
            break;
        }
    }
    if (!found)
        return fail(QStringLiteral("unknown_tool"), QStringLiteral("Unknown tool: %1").arg(name));
    if (!allows(*found))
        return fail(QStringLiteral("permission_denied"),
                    QStringLiteral("Tool %1 needs %2 permission.").arg(name, permissionLabel(found->minimum)));
    QString schemaError;
    if (!validateSchema(found->inputSchema, args, &schemaError))
        return fail(QStringLiteral("invalid_argument"), schemaError);
    if (needsConfirmation(*found, args))
        return fail(QStringLiteral("confirmation_required"),
                    QStringLiteral("This action changes or deletes data. Ask the user, then call again with confirm=true."));
    m_inToolInvoke = true;
    const Result r = ControlTools::invoke(this, name, args);
    m_inToolInvoke = false;
    if (r.ok && found->minimum != Permission::ReadOnly) {
        emit changed();
        emit resourcesChanged(topicsForTool(name, args));
    }
    return r;
}

} // namespace nb
