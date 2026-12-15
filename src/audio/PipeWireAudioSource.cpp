// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio/PipeWireAudioSource.h"

#include "core/Core.h"

#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <spa/param/audio/raw.h>
#include <spa/pod/builder.h>
#include <spa/utils/result.h>

#include <atomic>
#include <mutex>
#include <unistd.h>
#include <vector>

namespace nb {
namespace {

std::once_flag g_pwInit;

struct AudioCtx {
    pw_thread_loop *loop = nullptr;
    pw_context *context = nullptr;
    pw_core *core = nullptr;
    pw_stream *stream = nullptr;
    spa_hook listener{};
    spa_audio_info_raw info{};
    uint32_t targetNode = 0;
    QString targetName;
    bool captureSink = false;
    std::atomic<bool> running{false};
    std::atomic<bool> failed{false};
    PipeWireAudioSource::SamplesCallback onSamples;
    std::vector<float> scratch;
};

void onState(void *userdata, pw_stream_state old, pw_stream_state state, const char *error)
{
    Q_UNUSED(old);
    auto *ctx = static_cast<AudioCtx *>(userdata);
    if (state == PW_STREAM_STATE_ERROR) {
        ctx->failed = true;
        logError(QStringLiteral("audio"),
                 QStringLiteral("audio capture stream error: %1")
                     .arg(QString::fromUtf8(error ? error : "unknown")));
    }
}

void onParam(void *userdata, uint32_t id, const spa_pod *param)
{
    auto *ctx = static_cast<AudioCtx *>(userdata);
    if (!param || id != SPA_PARAM_Format)
        return;
    uint32_t mediaType = 0, mediaSubtype = 0;
    if (spa_format_parse(param, &mediaType, &mediaSubtype) < 0)
        return;
    if (mediaType != SPA_MEDIA_TYPE_audio || mediaSubtype != SPA_MEDIA_SUBTYPE_raw)
        return;
    if (spa_format_audio_raw_parse(param, &ctx->info) < 0)
        return;

    uint8_t buffer[512];
    spa_pod_builder b = SPA_POD_BUILDER_INIT(buffer, sizeof(buffer));
    const spa_pod *params[1];
    params[0] = static_cast<const spa_pod *>(spa_pod_builder_add_object(
        &b, SPA_TYPE_OBJECT_ParamBuffers, SPA_PARAM_Buffers, SPA_PARAM_BUFFERS_dataType,
        SPA_POD_Int((1u << SPA_DATA_MemFd) | (1u << SPA_DATA_MemPtr))));
    pw_stream_update_params(ctx->stream, params, 1);
    logInfo(QStringLiteral("audio"), QStringLiteral("negotiated %1 Hz, %2 channel(s), format %3")
                                         .arg(ctx->info.rate)
                                         .arg(ctx->info.channels)
                                         .arg(int(ctx->info.format)));
}

void onProcess(void *userdata)
{
    auto *ctx = static_cast<AudioCtx *>(userdata);
    pw_buffer *b = nullptr;
    while ((b = pw_stream_dequeue_buffer(ctx->stream))) {
        spa_buffer *buf = b->buffer;
        if (buf && buf->n_datas > 0) {
            spa_data &data = buf->datas[0];
            if (data.chunk && data.data && data.chunk->size > 0
                && (data.chunk->flags & SPA_CHUNK_FLAG_CORRUPTED) == 0) {
                const int channels = std::max(1, int(ctx->info.channels));
                const uint32_t bytesPerSample = 4; // F32
                const int frames = int(data.chunk->size / (bytesPerSample * uint32_t(channels)));
                const float *src = static_cast<const float *>(data.data);
                if (frames > 0 && ctx->onSamples) {
                    if (channels == 2) {
                        ctx->onSamples(src, frames);
                    } else {
                        ctx->scratch.resize(size_t(frames) * 2);
                        for (int i = 0; i < frames; ++i) {
                            const float v = src[size_t(i) * size_t(channels)];
                            ctx->scratch[size_t(i) * 2] = v;
                            ctx->scratch[size_t(i) * 2 + 1] = channels > 1 ? src[size_t(i) * size_t(channels) + 1] : v;
                        }
                        ctx->onSamples(ctx->scratch.data(), frames);
                    }
                }
            }
        }
        pw_stream_queue_buffer(ctx->stream, b);
    }
}

const pw_stream_events kEvents = {
    .version = PW_VERSION_STREAM_EVENTS,
    .state_changed = onState,
    .param_changed = onParam,
    .process = onProcess,
};

} // namespace

struct PipeWireAudioSource::Impl {
    AudioCtx ctx;
};

PipeWireAudioSource::PipeWireAudioSource()
    : d(new Impl)
{
    std::call_once(g_pwInit, []() { pw_init(nullptr, nullptr); });
}

PipeWireAudioSource::~PipeWireAudioSource()
{
    stop();
    delete d;
}

bool PipeWireAudioSource::start(uint32_t targetNode, const QString &targetName, bool captureSink,
                                SamplesCallback onSamples, ErrorCallback onError, QString *error)
{
    if (d->ctx.running)
        stop();
    AudioCtx &ctx = d->ctx;
    ctx.targetNode = targetNode;
    ctx.targetName = targetName;
    ctx.captureSink = captureSink;
    ctx.onSamples = std::move(onSamples);
    ctx.failed = false;

    ctx.loop = pw_thread_loop_new("nebula-audio", nullptr);
    if (!ctx.loop) {
        if (error)
            *error = QStringLiteral("Cannot create the audio thread loop.");
        return false;
    }
    ctx.context = pw_context_new(pw_thread_loop_get_loop(ctx.loop), nullptr, 0);
    if (!ctx.context || pw_thread_loop_start(ctx.loop) < 0) {
        if (error)
            *error = QStringLiteral("Cannot start the audio thread loop.");
        stop();
        return false;
    }

    pw_thread_loop_lock(ctx.loop);
    ctx.core = pw_context_connect(ctx.context, nullptr, 0);
    if (!ctx.core) {
        pw_thread_loop_unlock(ctx.loop);
        if (error)
            *error = QStringLiteral("Cannot connect to PipeWire for audio capture.");
        stop();
        return false;
    }

    pw_properties *props = pw_properties_new(PW_KEY_MEDIA_TYPE, "Audio", PW_KEY_MEDIA_CATEGORY,
                                            "Capture", PW_KEY_MEDIA_ROLE, "Production", nullptr);
    // The session manager resolves target.object by node name. Passing a raw
    // node id here makes WirePlumber fall back to the default source/monitor,
    // which would silently capture the wrong device. Keep the id only as a
    // fallback for unnamed test nodes.
    const QByteArray target = !targetName.isEmpty() ? targetName.toUtf8()
                                                    : QByteArray::number(targetNode);
    pw_properties_set(props, PW_KEY_TARGET_OBJECT, target.constData());
    pw_properties_set(props, PW_KEY_NODE_NAME, "nebula-audio-capture");
    if (captureSink)
        pw_properties_set(props, PW_KEY_STREAM_CAPTURE_SINK, "true");

    ctx.stream = pw_stream_new(ctx.core, "nebula audio capture", props);
    if (!ctx.stream) {
        pw_thread_loop_unlock(ctx.loop);
        if (error)
            *error = QStringLiteral("Cannot create the audio capture stream.");
        stop();
        return false;
    }
    pw_stream_add_listener(ctx.stream, &ctx.listener, &kEvents, &ctx);

    uint8_t buffer[1024];
    spa_pod_builder b = SPA_POD_BUILDER_INIT(buffer, sizeof(buffer));
    spa_audio_info_raw raw = SPA_AUDIO_INFO_RAW_INIT(.format = SPA_AUDIO_FORMAT_F32,
                                                     .rate = 48000,
                                                     .channels = 2);
    raw.position[0] = SPA_AUDIO_CHANNEL_FL;
    raw.position[1] = SPA_AUDIO_CHANNEL_FR;
    const spa_pod *params[1];
    params[0] = spa_format_audio_raw_build(&b, SPA_PARAM_EnumFormat, &raw);

    const int rc = pw_stream_connect(ctx.stream, PW_DIRECTION_INPUT, PW_ID_ANY,
                                     pw_stream_flags(PW_STREAM_FLAG_AUTOCONNECT
                                                     | PW_STREAM_FLAG_MAP_BUFFERS),
                                     params, 1);
    pw_thread_loop_unlock(ctx.loop);
    if (rc < 0) {
        if (error)
            *error = QStringLiteral("Cannot connect audio node %1: %2")
                         .arg(targetNode)
                         .arg(QString::fromUtf8(spa_strerror(rc)));
        stop();
        return false;
    }

    ctx.running = true;
    logInfo(QStringLiteral("audio"),
            QStringLiteral("capturing node %1 (%2)").arg(targetNode).arg(
                captureSink ? QStringLiteral("sink monitor") : QStringLiteral("stream/source")));
    Q_UNUSED(onError);
    return true;
}

void PipeWireAudioSource::stop()
{
    AudioCtx &ctx = d->ctx;
    ctx.running = false;
    if (ctx.stream) {
        if (ctx.loop)
            pw_thread_loop_lock(ctx.loop);
        pw_stream_disconnect(ctx.stream);
        pw_stream_destroy(ctx.stream);
        ctx.stream = nullptr;
        if (ctx.loop)
            pw_thread_loop_unlock(ctx.loop);
    }
    if (ctx.core) {
        if (ctx.loop)
            pw_thread_loop_lock(ctx.loop);
        pw_core_disconnect(ctx.core);
        ctx.core = nullptr;
        if (ctx.loop)
            pw_thread_loop_unlock(ctx.loop);
    }
    if (ctx.loop) {
        pw_thread_loop_stop(ctx.loop);
        if (ctx.context)
            pw_context_destroy(ctx.context);
        pw_thread_loop_destroy(ctx.loop);
        ctx.loop = nullptr;
        ctx.context = nullptr;
    }
    ctx.onSamples = nullptr;
}

bool PipeWireAudioSource::running() const
{
    return d->ctx.running.load() && !d->ctx.failed.load();
}

QString PipeWireAudioSource::name() const
{
    return QStringLiteral("node %1").arg(d->ctx.targetNode);
}

} // namespace nb
