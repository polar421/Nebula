// SPDX-License-Identifier: GPL-3.0-or-later
// Stream copy remux, used for MP4 conversion and for repairing crashed MKV files.
#pragma once

#include <QString>

namespace nb {

// Copies every stream of src into dst without re-encoding.
bool remuxFile(const QString &src, const QString &dst, const QString &format, QString *error);

// Reads container metadata for the library.
struct MediaInfo {
    bool valid = false;
    bool nebulaRecording = false;
    QString container;
    qint64 durationMs = 0;
    int width = 0;
    int height = 0;
    int audioStreams = 0;
    QString videoCodec;
    QString audioCodec;
    double fps = 0.0;
    qint64 bitrateKbps = 0;
    QString error;
};

MediaInfo probeMedia(const QString &path);

} // namespace nb
