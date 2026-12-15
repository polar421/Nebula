// SPDX-License-Identifier: GPL-3.0-or-later
#include "output/RecordingIdentity.h"

#include "core/Core.h"
#include "output/Recovery.h"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStorageInfo>
#include <QStringList>

#include <sys/stat.h>
#include <unistd.h>

namespace nb {
namespace {

QString escapeRegexChars(const QString &text)
{
    return QRegularExpression::escape(text);
}

QString qtDatePattern(const QString &format)
{
    const QString f = format.trimmed().isEmpty() ? QStringLiteral("yyyy-MM-dd") : format.trimmed();
    QString out;
    int i = 0;
    while (i < f.size()) {
        const QString rest = f.mid(i);
        auto take = [&](const char *token, const char *replacement) {
            const QString t = QString::fromLatin1(token);
            if (rest.startsWith(t)) {
                out += QString::fromLatin1(replacement);
                i += t.size();
                return true;
            }
            return false;
        };
        if (take("yyyy", "\\d{4}") || take("yy", "\\d{2}") || take("MMMM", "[^/\\\\]+?")
            || take("MMM", "[^/\\\\]+?") || take("MM", "\\d{2}") || take("dd", "\\d{2}")
            || take("HH", "\\d{2}") || take("hh", "\\d{2}") || take("mm", "\\d{2}")
            || take("ss", "\\d{2}") || take("zzz", "\\d{3}") || take("zz", "\\d{2}")
            || take("AP", "[AP]M") || take("ap", "[ap]m"))
            continue;
        const QChar ch = f.at(i++);
        if (ch == QLatin1Char('M') || ch == QLatin1Char('d') || ch == QLatin1Char('H')
            || ch == QLatin1Char('h') || ch == QLatin1Char('m') || ch == QLatin1Char('s')
            || ch == QLatin1Char('z'))
            out += QStringLiteral("\\d{1,2}");
        else
            out += escapeRegexChars(QString(ch));
    }
    return out.isEmpty() ? QStringLiteral("[^/\\\\]+") : out;
}

QString templatePattern(const AppSettings &settings)
{
    QString tpl = settings.filenameTemplate.trimmed();
    if (tpl.isEmpty())
        tpl = QStringLiteral("{date}_{time}");
    QString out;
    int i = 0;
    while (i < tpl.size()) {
        if (tpl.at(i) == QLatin1Char('{')) {
            const int close = tpl.indexOf(QLatin1Char('}'), i + 1);
            if (close > i) {
                const QString token = tpl.mid(i + 1, close - i - 1);
                if (token == QLatin1String("date"))
                    out += qtDatePattern(settings.dateFormat);
                else if (token == QLatin1String("time"))
                    out += qtDatePattern(settings.timeFormat);
                else if (token == QLatin1String("codec"))
                    out += QStringLiteral("(?:H264|HEVC)");
                else if (token == QLatin1String("resolution"))
                    out += QStringLiteral("\\d{2,5}x\\d{2,5}");
                else if (token == QLatin1String("fps"))
                    out += QStringLiteral("\\d{1,3}");
                else
                    out += escapeRegexChars(tpl.mid(i, close - i + 1));
                i = close + 1;
                continue;
            }
        }
        out += escapeRegexChars(QString(tpl.at(i++)));
    }
    // libavformat/Nebula removes some characters and simplifies whitespace.
    out.replace(QStringLiteral("\\ "), QStringLiteral("\\s+"));
    return out;
}

bool looksLikeLegacyRecordingName(const QString &fileName, const AppSettings &settings)
{
    const QFileInfo fi(fileName);
    const QString base = fi.completeBaseName();
    QStringList patterns;
    const QString configured = templatePattern(settings);
    if (!configured.isEmpty())
        patterns << configured;
    // The format Nebula used before the filename template was configurable.
    patterns << QStringLiteral("\\d{4}-\\d{2}-\\d{2}[_\\-]\\d{2}-\\d{2}-\\d{2}");
    for (const QString &p : patterns) {
        const QString re = QStringLiteral("^(?:%1)(?:_part\\d+|_\\d+)?(?: \\(recovered\\))?$")
                               .arg(p);
        if (QRegularExpression(re, QRegularExpression::CaseInsensitiveOption).match(base).hasMatch())
            return true;
    }
    return false;
}

bool supportedContainer(const QString &suffix, const MediaInfo &info)
{
    const QString container = info.container.toLower();
    if (suffix.compare(QStringLiteral("mkv"), Qt::CaseInsensitive) == 0)
        return container.contains(QStringLiteral("matroska"))
               || container.contains(QStringLiteral("webm"));
    if (suffix.compare(QStringLiteral("mp4"), Qt::CaseInsensitive) == 0)
        return container.contains(QStringLiteral("mp4")) || container.contains(QStringLiteral("mov"));
    return false;
}

bool supportedCodecs(const MediaInfo &info)
{
    const QString v = info.videoCodec.toLower();
    if (v != QStringLiteral("h264") && v != QStringLiteral("hevc"))
        return false;
    if (info.audioStreams > 0) {
        const QString a = info.audioCodec.toLower();
        if (a != QStringLiteral("aac") && a != QStringLiteral("opus"))
            return false;
    }
    return true;
}

bool journalBelongsTo(const QString &path)
{
    const QJsonObject j = readJournal(path);
    if (j.isEmpty())
        return false;
    const QString state = j.value(QStringLiteral("state")).toString();
    if (state != QStringLiteral("recording") && state != QStringLiteral("recovered"))
        return false;
    const QString recordedFile = j.value(QStringLiteral("file")).toString();
    return recordedFile.isEmpty() || recordedFile == QFileInfo(path).fileName();
}

} // namespace

bool isContainedRecordingFile(const QString &rootCanonical, const QString &path,
                              QString *fileName, QString *error)
{
    auto fail = [error](const QString &message) {
        if (error)
            *error = message;
        return false;
    };
    if (rootCanonical.isEmpty())
        return fail(QStringLiteral("The recordings folder is not available."));
    const QFileInfo rootInfo(rootCanonical);
    if (!rootInfo.exists() || !rootInfo.isDir() || rootInfo.canonicalFilePath() != rootCanonical)
        return fail(QStringLiteral("The recordings folder is not available."));
    const QString input = path.trimmed();
    if (input.isEmpty() || input.contains(QChar(0)))
        return fail(QStringLiteral("A recording path or name is required."));
    QFileInfo info(input);
    QString name;
    if (info.isAbsolute()) {
        const QString suggested = info.fileName();
        if (suggested.isEmpty() || suggested == QLatin1String(".") || suggested == QLatin1String(".."))
            return fail(QStringLiteral("The recording name is not valid."));
        const QFileInfo parentInfo(info.absolutePath());
        const QString parentCanonical = parentInfo.canonicalFilePath();
        if (parentCanonical != rootCanonical)
            return fail(QStringLiteral("The file is outside the recordings folder."));
        name = suggested;
    } else {
        if (input.contains(QLatin1Char('/')) || input.contains(QLatin1Char('\\'))
            || input == QLatin1String(".") || input == QLatin1String("..")
            || input.contains(QStringLiteral("..")))
            return fail(QStringLiteral("Recording paths must be a file name directly inside the recordings folder."));
        name = input;
    }
    if (name.isEmpty() || name == QLatin1String(".") || name == QLatin1String("..")
        || name.contains(QChar(0)))
        return fail(QStringLiteral("The recording name is not valid."));
    const QString candidate = rootCanonical + QLatin1Char('/') + name;
    struct stat st {};
    if (::lstat(QFile::encodeName(candidate).constData(), &st) != 0)
        return fail(QStringLiteral("The recording is not present in the recordings folder."));
    if (S_ISLNK(st.st_mode))
        return fail(QStringLiteral("Symlinks cannot be used as recordings."));
    if (!S_ISREG(st.st_mode))
        return fail(QStringLiteral("The target is not a regular recording file."));
    const QString canonical = QFileInfo(candidate).canonicalFilePath();
    if (canonical != candidate)
        return fail(QStringLiteral("The recording path does not resolve safely inside the recordings folder."));
    if (fileName)
        *fileName = name;
    return true;
}

RecordingIdentity inspectRecordingIdentity(const QString &path, const AppSettings &settings)
{
    RecordingIdentity out;
    const QFileInfo fi(path);
    if (fi.fileName().isEmpty())
        return out;
    if (fi.isSymLink()) {
        out.reason = QStringLiteral("Symlinks cannot be used as recordings.");
        return out;
    }
    if (!fi.exists() || !fi.isFile()) {
        out.reason = QStringLiteral("The target is not a regular recording file.");
        return out;
    }
    const QString suffix = fi.suffix().toLower();
    if (suffix != QStringLiteral("mkv") && suffix != QStringLiteral("mp4")) {
        out.reason = QStringLiteral("The file has an unsupported recording extension. Only .mkv and .mp4 are accepted.");
        return out;
    }
    out.media = probeMedia(path);
    out.validMedia = out.media.valid;
    out.hasJournal = journalBelongsTo(path);
    out.hasNebulaMarker = out.media.nebulaRecording;
    if (!out.validMedia) {
        out.reason = QStringLiteral("The file does not contain valid recording media.");
        return out;
    }
    if (!supportedContainer(suffix, out.media)) {
        out.reason = QStringLiteral("The file container does not match its recording extension.");
        return out;
    }
    if (!supportedCodecs(out.media)) {
        out.reason = QStringLiteral("The file uses codecs that Nebula recordings do not use.");
        return out;
    }
    if (out.hasNebulaMarker) {
        out.recognized = true;
        out.deletionEligible = true;
        return out;
    }
    if (out.hasJournal) {
        out.recognized = true;
        out.deletionEligible = true;
        out.legacy = true;
        return out;
    }
    if (looksLikeLegacyRecordingName(fi.fileName(), settings)) {
        out.recognized = true;
        out.deletionEligible = true;
        out.legacy = true;
        return out;
    }
    out.reason = QStringLiteral("The file is valid media but is not a recording recognized by Nebula.");
    return out;
}

bool validateRecordingDirectory(const QString &requested, QString *normalized,
                                QString *error, bool createIfMissing)
{
    auto fail = [error](const QString &message) {
        if (error)
            *error = message;
        return false;
    };
    QString dir = requested.trimmed();
    if (dir.isEmpty())
        return fail(QStringLiteral("The recordings folder must not be empty."));
    if (dir.contains(QChar(0)))
        return fail(QStringLiteral("The recordings folder contains an invalid character."));
    if (dir.startsWith(QLatin1Char('~')))
        dir = QDir::homePath() + dir.mid(1);
    QFileInfo requestedInfo(dir);
    if (!requestedInfo.isAbsolute())
        return fail(QStringLiteral("The recordings folder must be an absolute path."));
    const QString clean = QDir::cleanPath(dir);
    if (clean.isEmpty() || clean == QLatin1String("/"))
        return fail(QStringLiteral("The root filesystem cannot be used as the recordings folder."));
    // Reject symlinked path components. This prevents a directory change from
    // silently redirecting the recording library through a symlink.
    QStringList parts = clean.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    QString walk;
    for (int i = 0; i < parts.size(); ++i) {
        walk += QLatin1Char('/') + parts.at(i);
        struct stat st {};
        if (::lstat(QFile::encodeName(walk).constData(), &st) == 0) {
            if (S_ISLNK(st.st_mode))
                return fail(QStringLiteral("The recordings folder must not contain symlinks."));
            if (i == parts.size() - 1 && !S_ISDIR(st.st_mode))
                return fail(QStringLiteral("The recordings path is not a directory."));
        } else if (errno == ENOENT) {
            if (!createIfMissing)
                return fail(QStringLiteral("The recordings folder does not exist."));
            if (!QDir().mkpath(clean))
                return fail(QStringLiteral("The recordings folder could not be created."));
            struct stat created {};
            if (::lstat(QFile::encodeName(clean).constData(), &created) != 0
                || !S_ISDIR(created.st_mode))
                return fail(QStringLiteral("The recordings folder could not be created safely."));
            break;
        } else {
            return fail(QStringLiteral("The recordings folder cannot be inspected."));
        }
    }
    const QFileInfo fi(clean);
    if (!fi.exists() || !fi.isDir() || fi.isSymLink())
        return fail(QStringLiteral("The recordings path is not a usable directory."));
    const QStorageInfo storage(clean);
    if (!storage.isValid() || storage.isReadOnly())
        return fail(QStringLiteral("The recordings folder is not on a writable volume."));
    if (::access(QFile::encodeName(clean).constData(), W_OK | X_OK) != 0)
        return fail(QStringLiteral("The recordings folder is not writable."));
    if (normalized)
        *normalized = fi.canonicalFilePath().isEmpty() ? clean : fi.canonicalFilePath();
    return true;
}

} // namespace nb
