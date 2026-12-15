// SPDX-License-Identifier: GPL-3.0-or-later
// Thin libavformat wrapper used by recording (Matroska / MP4) and streaming (FLV).
#pragma once

#include <QString>

#include <mutex>

struct AVCodecContext;
struct AVFormatContext;
struct AVPacket;
struct AVRational;

namespace nb {

class MediaMuxer {
public:
    MediaMuxer();
    ~MediaMuxer();

    bool openFile(const QString &path, bool matroska, QString *error);
    bool openNetwork(const QString &url, QString *error, bool enhancedHevc = false);

    int addVideoStream(AVCodecContext *encoder, QString *error);
    int addAudioStream(AVCodecContext *encoder, QString *error, const QString &title = QString());
    bool writeHeader(QString *error);

    // Takes ownership of the packet. sourceTimeBase is the encoder time base.
    bool writePacket(AVPacket *packet, AVRational sourceTimeBase, int streamIndex, QString *error);

    bool finish();
    void abort();

    qint64 bytesWritten() const;
    QString target() const { return m_target; }
    bool isNetwork() const { return m_network; }
    AVFormatContext *context() const { return m_ctx; }
    std::mutex &writeMutex() { return m_writeMutex; }
    QString lastError() const { return m_lastError; }

private:
    bool openWith(AVFormatContext *ctx, const QString &target, bool network, QString *error,
                  bool enhancedHevc = false);

    AVFormatContext *m_ctx = nullptr;
    QString m_target;
    QString m_lastError;
    bool m_network = false;
    bool m_headerWritten = false;
    mutable std::mutex m_writeMutex;
};

} // namespace nb
