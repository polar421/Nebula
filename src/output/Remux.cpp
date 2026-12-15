// SPDX-License-Identifier: GPL-3.0-or-later
#include "output/Remux.h"

#include "core/Core.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/opt.h>
}

#include <QFile>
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

bool remuxFile(const QString &src, const QString &dst, const QString &format, QString *error)
{
    AVFormatContext *in = nullptr;
    if (avformat_open_input(&in, src.toUtf8().constData(), nullptr, nullptr) < 0) {
        if (error)
            *error = QStringLiteral("Cannot open %1").arg(src);
        return false;
    }
    if (avformat_find_stream_info(in, nullptr) < 0) {
        if (error)
            *error = QStringLiteral("Cannot read stream information from %1").arg(src);
        avformat_close_input(&in);
        return false;
    }

    AVFormatContext *out = nullptr;
    int rc = avformat_alloc_output_context2(&out, nullptr, format.toUtf8().constData(),
                                            dst.toUtf8().constData());
    if (rc < 0 || !out) {
        if (error)
            *error = QStringLiteral("Cannot create the output container.");
        avformat_close_input(&in);
        return false;
    }

    QVector<int> streamMap(in->nb_streams, -1);
    for (unsigned i = 0; i < in->nb_streams; ++i) {
        AVStream *st = in->streams[i];
        if (st->codecpar->codec_type != AVMEDIA_TYPE_VIDEO
            && st->codecpar->codec_type != AVMEDIA_TYPE_AUDIO)
            continue;
        AVStream *os = avformat_new_stream(out, nullptr);
        if (!os)
            continue;
        if (avcodec_parameters_copy(os->codecpar, st->codecpar) < 0)
            continue;
        os->codecpar->codec_tag = 0;
        os->time_base = st->time_base;
        streamMap[i] = os->index;
    }

    if (out->nb_streams == 0) {
        if (error)
            *error = QStringLiteral("The source has no usable streams.");
        avformat_free_context(out);
        avformat_close_input(&in);
        return false;
    }

    AVDictionary *opts = nullptr;
    if (format == QStringLiteral("matroska")) {
        av_dict_set(&opts, "cluster_time_limit", "2000", 0);
        av_dict_set(&opts, "cluster_size_limit", "4194304", 0);
    }
    if (avio_open2(&out->pb, dst.toUtf8().constData(), AVIO_FLAG_WRITE, nullptr, &opts) < 0) {
        if (error)
            *error = QStringLiteral("Cannot write %1").arg(dst);
        av_dict_free(&opts);
        avformat_free_context(out);
        avformat_close_input(&in);
        return false;
    }
    av_dict_free(&opts);

    if (in->metadata)
        av_dict_copy(&out->metadata, in->metadata, 0);
    av_dict_set(&out->metadata, "NEBULA_RECORDING", "1", 0);
    av_dict_set(&out->metadata, "comment", "Nebula recording v1", 0);

    if (avformat_write_header(out, nullptr) < 0) {
        if (error)
            *error = QStringLiteral("Cannot write the output header.");
        avio_closep(&out->pb);
        avformat_free_context(out);
        avformat_close_input(&in);
        return false;
    }

    AVPacket *pkt = av_packet_alloc();
    bool ok = true;
    while (av_read_frame(in, pkt) >= 0) {
        if (pkt->stream_index >= 0 && pkt->stream_index < int(in->nb_streams)) {
            const int target = streamMap[pkt->stream_index];
            if (target >= 0) {
                AVStream *is = in->streams[pkt->stream_index];
                AVStream *os = out->streams[target];
                av_packet_rescale_ts(pkt, is->time_base, os->time_base);
                pkt->stream_index = target;
                if (av_interleaved_write_frame(out, pkt) < 0)
                    ok = false;
            }
        }
        av_packet_unref(pkt);
    }
    av_packet_free(&pkt);
    if (av_write_trailer(out) < 0)
        ok = false;
    avio_closep(&out->pb);
    avformat_free_context(out);
    avformat_close_input(&in);

    if (!ok || !QFileInfo::exists(dst) || QFileInfo(dst).size() == 0) {
        if (error)
            *error = QStringLiteral("The output file could not be written.");
        QFile::remove(dst);
        return false;
    }
    logInfo(QStringLiteral("remux"), QStringLiteral("%1 -> %2").arg(src, dst));
    return true;
}

MediaInfo probeMedia(const QString &path)
{
    MediaInfo info;
    AVFormatContext *ctx = nullptr;
    if (avformat_open_input(&ctx, path.toUtf8().constData(), nullptr, nullptr) < 0) {
        info.error = QStringLiteral("Cannot open the file");
        return info;
    }
    if (avformat_find_stream_info(ctx, nullptr) < 0) {
        info.error = QStringLiteral("No stream information");
        avformat_close_input(&ctx);
        return info;
    }
    if (ctx->iformat && ctx->iformat->name)
        info.container = QString::fromUtf8(ctx->iformat->name);
    if (ctx->metadata) {
        const AVDictionaryEntry *tag = nullptr;
        while ((tag = av_dict_get(ctx->metadata, "", tag, AV_DICT_IGNORE_SUFFIX))) {
            const QString key = QString::fromUtf8(tag->key).toLower();
            const QString value = QString::fromUtf8(tag->value).trimmed();
            if ((key == QStringLiteral("nebula_recording") && value == QStringLiteral("1"))
                || (key == QStringLiteral("comment")
                    && value.startsWith(QStringLiteral("Nebula recording"), Qt::CaseInsensitive))) {
                info.nebulaRecording = true;
                break;
            }
        }
    }
    if (ctx->duration != AV_NOPTS_VALUE)
        info.durationMs = ctx->duration / 1000;
    if (ctx->bit_rate > 0)
        info.bitrateKbps = ctx->bit_rate / 1000;
    for (unsigned i = 0; i < ctx->nb_streams; ++i) {
        AVStream *st = ctx->streams[i];
        if (st->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && info.width == 0) {
            info.width = st->codecpar->width;
            info.height = st->codecpar->height;
            info.videoCodec = avcodec_get_name(st->codecpar->codec_id);
            if (st->avg_frame_rate.den > 0)
                info.fps = double(st->avg_frame_rate.num) / double(st->avg_frame_rate.den);
        } else if (st->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
            ++info.audioStreams;
            if (info.audioCodec.isEmpty())
                info.audioCodec = avcodec_get_name(st->codecpar->codec_id);
        }
    }
    info.valid = info.width > 0;
    if (info.durationMs == 0) {
        // Live-written Matroska may not carry a duration. Try the last timestamp.
        AVPacket *pkt = av_packet_alloc();
        int64_t lastDts = 0;
        AVStream *vst = nullptr;
        for (unsigned i = 0; i < ctx->nb_streams; ++i) {
            if (ctx->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_VIDEO) {
                vst = ctx->streams[i];
                break;
            }
        }
        if (vst) {
            while (av_read_frame(ctx, pkt) >= 0) {
                if (pkt->stream_index == int(vst->index) && pkt->dts != AV_NOPTS_VALUE)
                    lastDts = pkt->dts;
                av_packet_unref(pkt);
            }
            info.durationMs = av_rescale_q(lastDts, vst->time_base, AVRational{1, 1000});
        }
        av_packet_free(&pkt);
    }
    avformat_close_input(&ctx);
    return info;
}

} // namespace nb
