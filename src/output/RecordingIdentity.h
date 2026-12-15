// SPDX-License-Identifier: GPL-3.0-or-later
// Recording identity checks shared by the library, the MCP tools and the
// delete/rename file operations. A file is eligible for permanent deletion
// only when Nebula can prove it belongs to the recording library (embedded
// Nebula recording marker, an active/recovered Nebula journal, or a legacy
// recording created before the marker existed that passes strict media and
// filename validation).
#pragma once

#include "config/Config.h"
#include "output/Remux.h"

#include <QString>

namespace nb {

struct RecordingIdentity {
    bool recognized = false;
    bool deletionEligible = false;
    bool hasNebulaMarker = false;
    bool legacy = false;
    bool hasJournal = false;
    bool validMedia = false;
    QString reason;
    MediaInfo media;
};

RecordingIdentity inspectRecordingIdentity(const QString &path, const AppSettings &settings);

// True for a direct child of root that is a regular file and not a symlink.
bool isContainedRecordingFile(const QString &rootCanonical, const QString &path,
                              QString *fileName = nullptr, QString *error = nullptr);

// Validates a proposed recordings directory without creating or deleting
// recordings. Existing symlink components and unusable files are rejected.
bool validateRecordingDirectory(const QString &requested, QString *normalized,
                                QString *error, bool createIfMissing = true);

} // namespace nb
