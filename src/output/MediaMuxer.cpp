// SPDX-License-Identifier: GPL-3.0-or-later
#include "output/MediaMuxer.h"

#include "core/Core.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/opt.h>
}

#include <QFileInfo>

namespace nb {
namespace {

QString avError(int code)
{
    char buf[256] = {};
    av_strerror(code, buf, sizeof(buf));
    return QString::fromUtf8(buf);
}

} // namespace

MediaMuxer::MediaMuxer() = default;

MediaMuxer::~MediaMuxer()
{
    abort();
}

bool MediaMuxer::openFile(const QString &path, bool matroska, QString *error)
{
    abort();
    AVFormatContext *ctx = nullptr;
    const char *format = matroska ? "matroska" : "mp4";
    int rc = avformat_alloc_output_context2(&ctx, nullptr, format,
                                            path.toUtf8().constData());
    if (rc < 0 || !ctx) {
        if (error)
            *error = QStringLiteral("Cannot create the %1 muxer: %2")
                         .arg(QString::fromLatin1(format), avError(rc));
        return false;
    }
    return openWith(ctx, path, false, error);
}

bool MediaMuxer::openNetwork(const QString &url, QString *error, bool enhancedHevc)
{
    abort();
    AVFormatContext *ctx = nullptr;
    int rc = avformat_alloc_output_context2(&ctx, nullptr, "flv", url.toUtf8().constData());
    if (rc < 0 || !ctx) {
        if (error)
            *error = QStringLiteral("Cannot create the FLV stream muxer: %1").arg(avError(rc));
        return false;
    }
    return openWith(ctx, url, true, error, enhancedHevc);
}

bool MediaMuxer::openWith(AVFormatContext *ctx, const QString &target, bool network,
                          QString *error, bool enhancedHevc)
{
    m_ctx = ctx;
    m_target = target;
    m_network = network;
    m_headerWritten = false;

    AVDictionary *opts = nullptr;
    if (network) {
        av_dict_set(&opts, "rtmp_live", "live", 0);
        // Bound a stalled upload quickly; reconnection is owned by the engine
        // state machine so the UI can show attempts and the retry limit.
        av_dict_set(&opts, "rw_timeout", "8000000", 0);
        av_dict_set(&opts, "reconnect", "0", 0);
        av_dict_set(&opts, "flvflags", "no_duration_filesize", 0);
        av_dict_set(&opts, "tcp_nodelay", "1", 0);
        if (enhancedHevc)
            av_dict_set(&opts, "rtmp_enhanced_codecs", "hvc1", 0);
    } else {
        // Flush every packet and use live mode for Matroska: clusters are written
        // with known sizes as they are produced, so a killed process leaves a
        // valid file up to the last flushed cluster. The seek index can be added
        // later by the library ("Repair / index").
        m_ctx->flush_packets = 1;
        if (m_ctx->oformat->name && QByteArray(m_ctx->oformat->name) == QByteArrayLiteral("matroska")) {
            av_dict_set(&opts, "live", "1", 0);
            // Short clusters bound how much video a hard crash can lose.
            av_dict_set(&opts, "cluster_time_limit", "500", 0);
            av_dict_set(&opts, "cluster_size_limit", "2097152", 0);
        }
    }

    const int rc = avio_open2(&m_ctx->pb, target.toUtf8().constData(), AVIO_FLAG_WRITE, nullptr,
                              &opts);
    av_dict_free(&opts);
    if (rc < 0) {
        if (error) {
            *error = network ? QStringLiteral("Cannot connect to the streaming server: %1")
                                   .arg(avError(rc))
                             : QStringLiteral("Cannot open %1: %2").arg(target, avError(rc));
        }
        m_lastError = error ? *error : QString();
        avformat_free_context(m_ctx);
        m_ctx = nullptr;
        return false;
    }
    if (!network) {
        m_ctx->avoid_negative_ts = AVFMT_AVOID_NEG_TS_MAKE_NON_NEGATIVE;
        // Application-owned recording marker. The comment tag is portable to
        // MP4; NEBULA_RECORDING is also preserved in Matroska.
        av_dict_set(&m_ctx->metadata, "NEBULA_RECORDING", "1", 0);
        av_dict_set(&m_ctx->metadata, "comment", "Nebula recording v1", 0);
    }
    logInfo(QStringLiteral("muxer"),
            network ? QStringLiteral("opened network output")
                    : QStringLiteral("opened %1").arg(target));
    return true;
}

int MediaMuxer::addVideoStream(AVCodecContext *encoder, QString *error)
{
    if (!m_ctx) {
        if (error)
            *error = QStringLiteral("The muxer is not open.");
        return -1;
    }
    AVStream *st = avformat_new_stream(m_ctx, nullptr);
    if (!st) {
        if (error)
            *error = QStringLiteral("Cannot add a video stream to the container.");
        return -1;
    }
    const int rc = avcodec_parameters_from_context(st->codecpar, encoder);
    if (rc < 0) {
        if (error)
            *error = QStringLiteral("Cannot copy the video parameters: %1").arg(avError(rc));
        return -1;
    }
    st->time_base = encoder->time_base;
    st->avg_frame_rate = encoder->framerate;
    st->codecpar->codec_type = AVMEDIA_TYPE_VIDEO;
    if (m_network)
        st->codecpar->codec_tag = 0;
    return st->index;
}

int MediaMuxer::addAudioStream(AVCodecContext *encoder, QString *error, const QString &title)
{
    if (!m_ctx) {
        if (error)
            *error = QStringLiteral("The muxer is not open.");
        return -1;
    }
    AVStream *st = avformat_new_stream(m_ctx, nullptr);
    if (!st) {
        if (error)
            *error = QStringLiteral("Cannot add an audio stream to the container.");
        return -1;
    }
    const int rc = avcodec_parameters_from_context(st->codecpar, encoder);
    if (rc < 0) {
        if (error)
            *error = QStringLiteral("Cannot copy the audio parameters: %1").arg(avError(rc));
        return -1;
    }
    st->time_base = encoder->time_base;
    st->codecpar->codec_type = AVMEDIA_TYPE_AUDIO;
    if (!title.trimmed().isEmpty())
        av_dict_set(&st->metadata, "title", title.trimmed().toUtf8().constData(), 0);
    if (m_network)
        st->codecpar->codec_tag = 0;
    return st->index;
}

bool MediaMuxer::writeHeader(QString *error)
{
    if (!m_ctx) {
        if (error)
            *error = QStringLiteral("The muxer is not open.");
        return false;
    }
    const int rc = avformat_write_header(m_ctx, nullptr);
    if (rc < 0) {
        if (error)
            *error = QStringLiteral("Cannot write the container header: %1").arg(avError(rc));
        m_lastError = error ? *error : QString();
        return false;
    }
    m_headerWritten = true;
    return true;
}

bool MediaMuxer::writePacket(AVPacket *packet, AVRational sourceTimeBase, int streamIndex,
                             QString *error)
{
    if (!m_ctx || !packet) {
        av_packet_free(&packet);
        return false;
    }
    if (streamIndex < 0 || streamIndex >= int(m_ctx->nb_streams)) {
        av_packet_free(&packet);
        if (error)
            *error = QStringLiteral("Invalid stream index.");
        return false;
    }
    AVStream *st = m_ctx->streams[streamIndex];
    av_packet_rescale_ts(packet, sourceTimeBase, st->time_base);
    packet->stream_index = streamIndex;
    int rc = 0;
    {
        std::lock_guard<std::mutex> lock(m_writeMutex);
        rc = av_interleaved_write_frame(m_ctx, packet); // takes ownership
    }
    if (rc < 0) {
        m_lastError = QStringLiteral("Cannot write to the output: %1").arg(avError(rc));
        if (error)
            *error = m_lastError;
        return false;
    }
    return true;
}

bool MediaMuxer::finish()
{
    if (!m_ctx)
        return false;
    bool ok = true;
    if (m_headerWritten) {
        std::lock_guard<std::mutex> lock(m_writeMutex);
        if (av_write_trailer(m_ctx) < 0)
            ok = false;
    }
    if (m_ctx->pb)
        avio_closep(&m_ctx->pb);
    avformat_free_context(m_ctx);
    m_ctx = nullptr;
    m_headerWritten = false;
    return ok;
}

void MediaMuxer::abort()
{
    if (!m_ctx)
        return;
    if (m_ctx->pb)
        avio_closep(&m_ctx->pb);
    avformat_free_context(m_ctx);
    m_ctx = nullptr;
    m_headerWritten = false;
}

qint64 MediaMuxer::bytesWritten() const
{
    if (!m_ctx)
        return 0;
    if (m_network) {
        if (m_ctx->pb)
            return int64_t(avio_tell(m_ctx->pb));
        return 0;
    }
    return QFileInfo(m_target).size();
}

} // namespace nb
