// SPDX-License-Identifier: GPL-3.0-or-later
#include "encode/AudioEncoder.h"

#include "core/Core.h"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
}

#include <algorithm>
#include <cstring>

namespace nb {

AudioEncoder::AudioEncoder() = default;

AudioEncoder::~AudioEncoder()
{
    close();
}

bool AudioEncoder::open(int sampleRate, int channels, int bitrateKbps, QString *error)
{
    return open(QStringLiteral("aac"), sampleRate, channels, bitrateKbps, error);
}

bool AudioEncoder::open(const QString &codecName, int sampleRate, int channels, int bitrateKbps,
                        QString *error)
{
    close();
    m_codecName = codecName.trimmed().toLower();
    if (m_codecName != QStringLiteral("aac") && m_codecName != QStringLiteral("opus")) {
        if (error)
            *error = QStringLiteral("Unsupported audio codec: %1").arg(codecName);
        return false;
    }
    const bool opus = m_codecName == QStringLiteral("opus");
    if (opus && sampleRate != 48000) {
        if (error)
            *error = QStringLiteral("Opus supports 48 kHz only.");
        return false;
    }
    const AVCodec *codec = nullptr;
    if (opus) {
        codec = avcodec_find_encoder_by_name("libopus");
        if (!codec)
            codec = avcodec_find_encoder_by_name("opus");
    } else {
        codec = avcodec_find_encoder_by_name("aac");
    }
    if (!codec) {
        if (error)
            *error = opus ? QStringLiteral("The Opus encoder is not available in this FFmpeg build.")
                          : QStringLiteral("The AAC encoder is not available in this FFmpeg build.");
        return false;
    }
    m_ctx = avcodec_alloc_context3(codec);
    if (!m_ctx) {
        if (error)
            *error = QStringLiteral("Cannot allocate the audio encoder.");
        return false;
    }
    m_sampleRate = sampleRate;
    m_channels = channels;
    m_bitrateKbps = bitrateKbps;
    m_ctx->sample_rate = sampleRate;
    av_channel_layout_default(&m_ctx->ch_layout, channels);
    // libopus accepts packed float (flt) or signed 16-bit samples, while the
    // AAC encoder accepts planar float (fltp). Keep the internal FIFO planar
    // and pack only when the encoder needs interleaved samples.
    m_ctx->sample_fmt = opus ? AV_SAMPLE_FMT_FLT : AV_SAMPLE_FMT_FLTP;
    m_ctx->bit_rate = int64_t(bitrateKbps) * 1000;
    m_ctx->time_base = AVRational{1, sampleRate};
    if (!opus)
        m_ctx->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;

    AVDictionary *opts = nullptr;
    if (opus)
        av_dict_set(&opts, "application", "audio", 0);
    else
        av_dict_set(&opts, "aac_coder", "fast", 0);
    const int rc = avcodec_open2(m_ctx, codec, &opts);
    av_dict_free(&opts);
    if (rc < 0) {
        if (error) {
            char buf[256] = {};
            av_strerror(rc, buf, sizeof(buf));
            *error = QStringLiteral("Cannot open the %1 encoder: %2")
                         .arg(opus ? QStringLiteral("Opus") : QStringLiteral("AAC"),
                              QString::fromUtf8(buf));
        }
        avcodec_free_context(&m_ctx);
        return false;
    }
    m_frameSize = m_ctx->frame_size > 0 ? m_ctx->frame_size : 1024;
    m_frame = av_frame_alloc();
    m_frame->format = m_ctx->sample_fmt;
    m_frame->ch_layout = m_ctx->ch_layout;
    m_frame->sample_rate = sampleRate;
    m_frame->nb_samples = m_frameSize;
    if (av_frame_get_buffer(m_frame, 0) < 0) {
        if (error)
            *error = QStringLiteral("Cannot allocate the audio frame.");
        close();
        return false;
    }

    // Avoid a converter in the common 48 kHz stereo case. Other rates or a
    // mono mix go through libswresample, which keeps sync exact.
    if (sampleRate != 48000 || channels != 2) {
        AVChannelLayout inLayout{};
        AVChannelLayout outLayout{};
        av_channel_layout_default(&inLayout, 2);
        av_channel_layout_default(&outLayout, channels);
        const int sr = swr_alloc_set_opts2(&m_swr, &outLayout, AV_SAMPLE_FMT_FLTP, sampleRate,
                                           &inLayout, AV_SAMPLE_FMT_FLT, 48000, 0, nullptr);
        av_channel_layout_uninit(&inLayout);
        av_channel_layout_uninit(&outLayout);
        if (sr < 0 || !m_swr || swr_init(m_swr) < 0) {
            if (error)
                *error = QStringLiteral("Cannot initialise the audio converter.");
            close();
            return false;
        }
    }
    m_planar.assign(size_t(m_channels), {});
    for (auto &p : m_planar)
        p.reserve(size_t(m_frameSize) * 2);
    m_pts = 0;
    return true;
}

void AudioEncoder::feed(const float *stereo, int frames, std::vector<AVPacket *> &packets)
{
    if (!m_ctx || frames <= 0 || !stereo)
        return;
    if (!m_swr) {
        for (int i = 0; i < frames; ++i) {
            m_planar[0].push_back(stereo[size_t(i) * 2]);
            m_planar[1].push_back(stereo[size_t(i) * 2 + 1]);
        }
    } else {
        const int maxOut = swr_get_out_samples(m_swr, frames) + 32;
        std::vector<std::vector<float>> out(size_t(m_channels),
                                            std::vector<float>(size_t(maxOut), 0.0f));
        std::vector<uint8_t *> outPtrs;
        outPtrs.resize(size_t(m_channels));
        for (int c = 0; c < m_channels; ++c)
            outPtrs[size_t(c)] = reinterpret_cast<uint8_t *>(out[size_t(c)].data());
        const uint8_t *inPtrs[1] = {reinterpret_cast<const uint8_t *>(stereo)};
        const int got = swr_convert(m_swr, outPtrs.data(), maxOut, inPtrs, frames);
        if (got > 0) {
            for (int c = 0; c < m_channels; ++c)
                m_planar[size_t(c)].insert(m_planar[size_t(c)].end(), out[size_t(c)].begin(),
                                           out[size_t(c)].begin() + got);
        }
    }
    while (int(m_planar[0].size()) >= m_frameSize)
        encodeFrame(packets);
}

void AudioEncoder::encodeFrame(std::vector<AVPacket *> &packets)
{
    if (!m_ctx || !m_frame)
        return;
    if (av_frame_make_writable(m_frame) < 0)
        return;
    const int n = m_frameSize;
    if (m_frame->format == AV_SAMPLE_FMT_FLT) {
        float *dst = reinterpret_cast<float *>(m_frame->data[0]);
        for (int i = 0; i < n; ++i)
            for (int c = 0; c < m_channels; ++c)
                dst[size_t(i) * size_t(m_channels) + size_t(c)] = m_planar[size_t(c)][size_t(i)];
        for (auto &p : m_planar)
            p.erase(p.begin(), p.begin() + n);
    } else {
        for (int c = 0; c < m_channels; ++c) {
            float *dst = reinterpret_cast<float *>(m_frame->data[c]);
            auto &src = m_planar[size_t(c)];
            std::copy(src.begin(), src.begin() + n, dst);
            src.erase(src.begin(), src.begin() + n);
        }
    }
    m_frame->pts = m_pts;
    m_pts += n;

    int rc = avcodec_send_frame(m_ctx, m_frame);
    if (rc == AVERROR(EAGAIN)) {
        AVPacket *tmp = av_packet_alloc();
        while (avcodec_receive_packet(m_ctx, tmp) == 0) {
            packets.push_back(tmp);
            tmp = av_packet_alloc();
        }
        av_packet_free(&tmp);
        rc = avcodec_send_frame(m_ctx, m_frame);
    }
    if (rc < 0)
        return;
    while (true) {
        AVPacket *pkt = av_packet_alloc();
        if (avcodec_receive_packet(m_ctx, pkt) < 0) {
            av_packet_free(&pkt);
            break;
        }
        packets.push_back(pkt);
    }
}

void AudioEncoder::flush(std::vector<AVPacket *> &packets)
{
    if (!m_ctx)
        return;
    if (m_swr) {
        const int maxOut = 4096;
        std::vector<std::vector<float>> out(size_t(m_channels),
                                            std::vector<float>(size_t(maxOut), 0.0f));
        std::vector<uint8_t *> outPtrs;
        outPtrs.resize(size_t(m_channels));
        for (int c = 0; c < m_channels; ++c)
            outPtrs[size_t(c)] = reinterpret_cast<uint8_t *>(out[size_t(c)].data());
        const int got = swr_convert(m_swr, outPtrs.data(), maxOut, nullptr, 0);
        if (got > 0) {
            for (int c = 0; c < m_channels; ++c)
                m_planar[size_t(c)].insert(m_planar[size_t(c)].end(), out[size_t(c)].begin(),
                                           out[size_t(c)].begin() + got);
        }
    }
    while (int(m_planar[0].size()) > 0) {
        const int missing = m_frameSize - int(m_planar[0].size());
        if (missing > 0) {
            for (auto &p : m_planar)
                p.insert(p.end(), size_t(missing), 0.0f);
        }
        encodeFrame(packets);
    }
    avcodec_send_frame(m_ctx, nullptr);
    while (true) {
        AVPacket *pkt = av_packet_alloc();
        if (avcodec_receive_packet(m_ctx, pkt) < 0) {
            av_packet_free(&pkt);
            break;
        }
        packets.push_back(pkt);
    }
}

void AudioEncoder::close()
{
    if (m_frame)
        av_frame_free(&m_frame);
    if (m_swr) {
        swr_free(&m_swr);
        m_swr = nullptr;
    }
    if (m_ctx)
        avcodec_free_context(&m_ctx);
    m_planar.clear();
    m_pts = 0;
}

} // namespace nb
