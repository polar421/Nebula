// SPDX-License-Identifier: GPL-3.0-or-later
// Audio encoder for one audio track. Input is always interleaved 48 kHz stereo
// float from AudioEngine; the encoder converts sample rate and channel layout
// when the selected output quality needs it.
#pragma once

#include <QString>

#include <vector>

struct AVCodecContext;
struct AVPacket;
struct AVFrame;
struct SwrContext;

namespace nb {

class AudioEncoder {
public:
    AudioEncoder();
    ~AudioEncoder();

    // Opens AAC (default signature kept for callers and tests).
    bool open(int sampleRate, int channels, int bitrateKbps, QString *error);
    // Opens "aac" or "opus", converting from 48 kHz stereo input as needed.
    bool open(const QString &codecName, int sampleRate, int channels, int bitrateKbps,
              QString *error);
    // Adds 48 kHz stereo samples to the internal FIFO and emits complete frames.
    void feed(const float *stereo, int frames, std::vector<AVPacket *> &packets);
    void flush(std::vector<AVPacket *> &packets);
    void close();

    AVCodecContext *context() const { return m_ctx; }
    int frameSize() const { return m_frameSize; }
    int sampleRate() const { return m_sampleRate; }
    int channels() const { return m_channels; }
    int64_t samplesEncoded() const { return m_pts; }
    int bitrateKbps() const { return m_bitrateKbps; }
    QString codecName() const { return m_codecName; }

private:
    void encodeFrame(std::vector<AVPacket *> &packets);

    AVCodecContext *m_ctx = nullptr;
    AVFrame *m_frame = nullptr;
    SwrContext *m_swr = nullptr;
    std::vector<std::vector<float>> m_planar;
    QString m_codecName = QStringLiteral("aac");
    int m_frameSize = 1024;
    int m_sampleRate = 48000;
    int m_channels = 2;
    int m_bitrateKbps = 192;
    int64_t m_pts = 0;
};

} // namespace nb
