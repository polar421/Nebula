// SPDX-License-Identifier: GPL-3.0-or-later
#include "capture/PipeWireVideo.h"

#include "core/Core.h"

#include <QDateTime>
#include <QSize>

#include <pipewire/pipewire.h>
#include <spa/buffer/meta.h>
#include <spa/param/video/format-utils.h>
#include <spa/param/video/raw.h>
#include <spa/pod/builder.h>
#include <spa/utils/result.h>

#include <functional>

#include <atomic>
#include <cstring>
#include <mutex>
#include <unistd.h>

namespace nb {
namespace {

std::once_flag g_pwInit;

struct VideoFormatInfo {
    bool operator<(const VideoFormatInfo &o) const { return spaFormat < o.spaFormat; }
    uint32_t spaFormat = 0;
    FrameFormat frameFormat = FrameFormat::BGRX;
};

struct CaptureCtx {
    pw_thread_loop *loop = nullptr;
    pw_context *context = nullptr;
    pw_core *core = nullptr;
    pw_stream *stream = nullptr;
    spa_hook streamListener{};
    spa_video_info_raw info{};
    bool negotiated = false;
    uint32_t nodeId = 0;
    int fps = 60;
    std::atomic<bool> running{false};
    std::atomic<bool> failed{false};
    std::function<void(const FramePtr &)> onFrame;
    std::function<void(const QString &)> onError;
    std::function<void(const QString &)> onInfo;
    uint64_t sequence = 0;
    int64_t startNs = 0;
    QString description;
};

FrameFormat formatFromSpa(uint32_t spa)
{
    switch (spa) {
    case SPA_VIDEO_FORMAT_BGRx: return FrameFormat::BGRX;
    case SPA_VIDEO_FORMAT_BGRA: return FrameFormat::BGRA;
    case SPA_VIDEO_FORMAT_RGBx: return FrameFormat::RGBX;
    case SPA_VIDEO_FORMAT_RGBA: return FrameFormat::RGBA;
    default: return FrameFormat::BGRX;
    }
}

void onStateChanged(void *userdata, pw_stream_state old, pw_stream_state state, const char *error)
{
    Q_UNUSED(old);
    auto *ctx = static_cast<CaptureCtx *>(userdata);
    if (state == PW_STREAM_STATE_ERROR) {
        ctx->failed = true;
        if (ctx->onError)
            ctx->onError(QStringLiteral("PipeWire capture stream error: %1")
                             .arg(QString::fromUtf8(error ? error : "unknown")));
    } else if (state == PW_STREAM_STATE_STREAMING) {
        logInfo(QStringLiteral("pipewire"), QStringLiteral("screen stream is running"));
    }
}

void onParamChanged(void *userdata, uint32_t id, const spa_pod *param)
{
    auto *ctx = static_cast<CaptureCtx *>(userdata);
    if (!param || id != SPA_PARAM_Format)
        return;

    uint32_t mediaType = 0, mediaSubtype = 0;
    if (spa_format_parse(param, &mediaType, &mediaSubtype) < 0)
        return;
    if (mediaType != SPA_MEDIA_TYPE_video || mediaSubtype != SPA_MEDIA_SUBTYPE_raw)
        return;
    if (spa_format_video_raw_parse(param, &ctx->info) < 0)
        return;
    ctx->negotiated = true;
    const char *fmtName = "unknown";
    switch (ctx->info.format) {
    case SPA_VIDEO_FORMAT_BGRx: fmtName = "BGRx"; break;
    case SPA_VIDEO_FORMAT_BGRA: fmtName = "BGRA"; break;
    case SPA_VIDEO_FORMAT_RGBx: fmtName = "RGBx"; break;
    case SPA_VIDEO_FORMAT_RGBA: fmtName = "RGBA"; break;
    default: break;
    }
    ctx->description = QStringLiteral("%1x%2 %3")
                           .arg(ctx->info.size.width)
                           .arg(ctx->info.size.height)
                           .arg(QString::fromUtf8(fmtName));

    // Ask for shared memory. SPA_DATA_MemFd is mapped by PW_STREAM_FLAG_MAP_BUFFERS,
    // MemPtr is the last-resort fallback.
    uint8_t buffer[1024];
    spa_pod_builder b = SPA_POD_BUILDER_INIT(buffer, sizeof(buffer));
    const spa_pod *params[3];
    uint32_t dataTypes = (1u << SPA_DATA_MemFd) | (1u << SPA_DATA_MemPtr);
    params[0] = static_cast<const spa_pod *>(spa_pod_builder_add_object(
        &b, SPA_TYPE_OBJECT_ParamBuffers, SPA_PARAM_Buffers, SPA_PARAM_BUFFERS_dataType,
        SPA_POD_Int(dataTypes)));
    params[1] = static_cast<const spa_pod *>(spa_pod_builder_add_object(
        &b, SPA_TYPE_OBJECT_ParamMeta, SPA_PARAM_Meta, SPA_PARAM_META_type,
        SPA_POD_Id(SPA_META_Header), SPA_PARAM_META_size, SPA_POD_Int(sizeof(spa_meta_header))));
    params[2] = static_cast<const spa_pod *>(spa_pod_builder_add_object(
        &b, SPA_TYPE_OBJECT_ParamMeta, SPA_PARAM_Meta, SPA_PARAM_META_type,
        SPA_POD_Id(SPA_META_VideoCrop), SPA_PARAM_META_size, SPA_POD_Int(sizeof(spa_meta_region))));
    pw_stream_update_params(ctx->stream, params, 3);

    if (ctx->onInfo)
        ctx->onInfo(ctx->description);
    logInfo(QStringLiteral("pipewire"),
            QStringLiteral("negotiated %1 (data: shared memory)").arg(ctx->description));
}

void onProcess(void *userdata)
{
    auto *ctx = static_cast<CaptureCtx *>(userdata);
    pw_buffer *b = nullptr;
    // Keep only the newest buffer.
    while (pw_buffer *next = pw_stream_dequeue_buffer(ctx->stream)) {
        if (b)
            pw_stream_queue_buffer(ctx->stream, b);
        b = next;
    }
    if (!b)
        return;

    spa_buffer *buf = b->buffer;
    if (!buf || buf->n_datas == 0) {
        pw_stream_queue_buffer(ctx->stream, b);
        return;
    }
    spa_data &data = buf->datas[0];
    if (!data.chunk || !data.data
        || (data.chunk->flags & SPA_CHUNK_FLAG_CORRUPTED) != 0 || data.chunk->size == 0) {
        pw_stream_queue_buffer(ctx->stream, b);
        return;
    }

    int width = int(ctx->info.size.width);
    int height = int(ctx->info.size.height);
    if (width <= 0 || height <= 0) {
        pw_stream_queue_buffer(ctx->stream, b);
        return;
    }

    auto frame = std::make_shared<VideoFrame>();
    frame->format = formatFromSpa(ctx->info.format);
    frame->source = QStringLiteral("pipewire:%1").arg(ctx->nodeId);

    // Window capture on KWin reports the real content rect through VideoCrop.
    int cropX = 0, cropY = 0, cropW = width, cropH = height;
    if (auto *region = static_cast<spa_meta_region *>(
            spa_buffer_find_meta_data(buf, SPA_META_VideoCrop, sizeof(spa_meta_region)))) {
        if (region->region.size.width > 0 && region->region.size.height > 0
            && region->region.size.width <= uint32_t(width)
            && region->region.size.height <= uint32_t(height)) {
            cropX = std::max(0, region->region.position.x);
            cropY = std::max(0, region->region.position.y);
            cropW = int(region->region.size.width);
            cropH = int(region->region.size.height);
        }
    }

    const int srcStride = data.chunk->stride != 0 ? std::abs(data.chunk->stride) : width * 4;
    const uint8_t *base = static_cast<const uint8_t *>(data.data) + data.chunk->offset;
    const int rowBytes = cropW * 4;

    frame->width = cropW;
    frame->height = cropH;
    frame->stride = rowBytes;
    frame->pixels.resize(size_t(rowBytes) * size_t(cropH));

    // Flip handling: KWin reports buffers top-down. If a producer sends a negative
    // stride the rows are bottom-up, so copy in reverse.
    for (int y = 0; y < cropH; ++y) {
        const int srcY = data.chunk->stride < 0 ? (height - 1 - (cropY + y)) : (cropY + y);
        const uint8_t *src = base + int64_t(srcY) * srcStride + int64_t(cropX) * 4;
        uint8_t *dst = frame->pixels.data() + size_t(y) * size_t(rowBytes);
        const int available = (width - cropX) * 4;
        std::memcpy(dst, src, size_t(std::min(rowBytes, available)));
    }

    const int64_t nowNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                              std::chrono::steady_clock::now().time_since_epoch())
                              .count();
    frame->ptsNs = nowNs;
    frame->sequence = ++ctx->sequence;

    if (ctx->onFrame)
        ctx->onFrame(frame);

    pw_stream_queue_buffer(ctx->stream, b);
}

const pw_stream_events kStreamEvents = {
    .version = PW_VERSION_STREAM_EVENTS,
    .state_changed = onStateChanged,
    .param_changed = onParamChanged,
    .process = onProcess,
};

} // namespace

struct PipeWireVideo::Impl {
    CaptureCtx ctx;
};

PipeWireVideo::PipeWireVideo()
    : d(new Impl)
{
    std::call_once(g_pwInit, []() { pw_init(nullptr, nullptr); });
}

PipeWireVideo::~PipeWireVideo()
{
    stop();
    delete d;
}

bool PipeWireVideo::start(uint32_t nodeId, quint64 serial, int pipewireFd, int requestedFps,
                          FrameCallback onFrame, ErrorCallback onError, InfoCallback onInfo,
                          QString *error)
{
    if (d->ctx.running)
        stop();

    CaptureCtx &ctx = d->ctx;
    ctx.nodeId = nodeId;
    ctx.fps = std::max(1, requestedFps);
    ctx.onFrame = std::move(onFrame);
    ctx.onError = std::move(onError);
    ctx.onInfo = std::move(onInfo);
    ctx.negotiated = false;
    ctx.failed = false;
    ctx.sequence = 0;

    ctx.loop = pw_thread_loop_new("nebula-video", nullptr);
    if (!ctx.loop) {
        if (error)
            *error = QStringLiteral("Cannot create the PipeWire thread loop.");
        return false;
    }
    ctx.context = pw_context_new(pw_thread_loop_get_loop(ctx.loop), nullptr, 0);
    if (!ctx.context) {
        if (error)
            *error = QStringLiteral("Cannot create the PipeWire context.");
        pw_thread_loop_destroy(ctx.loop);
        ctx.loop = nullptr;
        return false;
    }
    if (pw_thread_loop_start(ctx.loop) < 0) {
        if (error)
            *error = QStringLiteral("Cannot start the PipeWire thread loop.");
        pw_context_destroy(ctx.context);
        pw_thread_loop_destroy(ctx.loop);
        ctx.loop = nullptr;
        ctx.context = nullptr;
        return false;
    }

    pw_thread_loop_lock(ctx.loop);
    if (pipewireFd >= 0)
        ctx.core = pw_context_connect_fd(ctx.context, ::dup(pipewireFd), nullptr, 0);
    else
        ctx.core = pw_context_connect(ctx.context, nullptr, 0);
    if (!ctx.core) {
        pw_thread_loop_unlock(ctx.loop);
        if (error)
            *error = QStringLiteral("Cannot connect to PipeWire. Is the PipeWire daemon running?");
        stop();
        return false;
    }

    pw_properties *props = pw_properties_new(
        PW_KEY_MEDIA_TYPE, "Video", PW_KEY_MEDIA_CATEGORY, "Capture", PW_KEY_MEDIA_ROLE, "Screen",
        nullptr);
    pw_properties_set(props, PW_KEY_NODE_NAME, "nebula-capture");
    // WirePlumber resolves target.object as object.serial, never as a node id.
    // The portal serial is therefore the only correct modern target. When the
    // portal is older than version 6 there is no serial, so fall back to the
    // deprecated node.target id, which pw_stream_connect() fills in.
    uint32_t targetId = nodeId;
    if (serial != 0) {
        pw_properties_set(props, PW_KEY_TARGET_OBJECT,
                          QByteArray::number(qulonglong(serial)).constData());
        targetId = PW_ID_ANY;
    }

    ctx.stream = pw_stream_new(ctx.core, "nebula screen capture", props);
    if (!ctx.stream) {
        pw_thread_loop_unlock(ctx.loop);
        if (error)
            *error = QStringLiteral("Cannot create the PipeWire capture stream.");
        stop();
        return false;
    }
    pw_stream_add_listener(ctx.stream, &ctx.streamListener, &kStreamEvents, &ctx);

    uint8_t buffer[2048];
    spa_pod_builder b = SPA_POD_BUILDER_INIT(buffer, sizeof(buffer));
    spa_rectangle defRect = SPA_RECTANGLE(1920, 1080);
    spa_rectangle minRect = SPA_RECTANGLE(1, 1);
    spa_rectangle maxRect = SPA_RECTANGLE(8192, 4320);
    spa_fraction defRate = SPA_FRACTION(ctx.fps, 1);
    spa_fraction minRate = SPA_FRACTION(1, 1);
    spa_fraction maxRate = SPA_FRACTION(240, 1);

    const spa_pod *params[1];
    params[0] = static_cast<const spa_pod *>(spa_pod_builder_add_object(
        &b, SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat, SPA_FORMAT_mediaType,
        SPA_POD_Id(SPA_MEDIA_TYPE_video), SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
        SPA_FORMAT_VIDEO_format,
        SPA_POD_CHOICE_ENUM_Id(4, SPA_VIDEO_FORMAT_BGRx, SPA_VIDEO_FORMAT_BGRA,
                               SPA_VIDEO_FORMAT_RGBx, SPA_VIDEO_FORMAT_RGBA),
        SPA_FORMAT_VIDEO_size,
        SPA_POD_CHOICE_RANGE_Rectangle(&defRect, &minRect, &maxRect),
        SPA_FORMAT_VIDEO_framerate,
        SPA_POD_CHOICE_RANGE_Fraction(&defRate, &minRate, &maxRate)));

    const int rc = pw_stream_connect(ctx.stream, PW_DIRECTION_INPUT, targetId,
                                     pw_stream_flags(PW_STREAM_FLAG_AUTOCONNECT
                                                     | PW_STREAM_FLAG_MAP_BUFFERS),
                                     params, 1);
    pw_thread_loop_unlock(ctx.loop);

    if (rc < 0) {
        if (error)
            *error = QStringLiteral("Cannot connect to capture node %1: %2")
                         .arg(nodeId)
                         .arg(QString::fromUtf8(spa_strerror(rc)));
        stop();
        return false;
    }

    ctx.running = true;
    logInfo(QStringLiteral("pipewire"),
            QStringLiteral("capturing video node %1 (serial %2) via %3")
                .arg(nodeId)
                .arg(serial)
                .arg(pipewireFd >= 0 ? QStringLiteral("portal fd")
                                     : QStringLiteral("default daemon")));
    return true;
}

void PipeWireVideo::stop()
{
    CaptureCtx &ctx = d->ctx;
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
    ctx.onFrame = nullptr;
    ctx.onError = nullptr;
    ctx.onInfo = nullptr;
}

bool PipeWireVideo::running() const
{
    return d->ctx.running.load() && !d->ctx.failed.load();
}

QSize PipeWireVideo::negotiatedSize() const
{
    return QSize(int(d->ctx.info.size.width), int(d->ctx.info.size.height));
}

QString PipeWireVideo::negotiatedDescription() const
{
    return d->ctx.description;
}

} // namespace nb
