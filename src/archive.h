#pragma once

#include <QList>
#include <QString>

// What bsdtar says is inside an archive, and the small rules for extracting it
// that need no process to test.
namespace Archive {

struct Entry {
    QString path; // As stored, without a trailing slash for folders.
    qint64 size = 0;
    bool isDir = false;
};

// Parses `bsdtar -tvf` output, run with LC_ALL=C.UTF-8 so the columns and
// dates are always in the same shape.
QList<Entry> parseListing(const QString &output);

// bsdtar reads the names it is given as patterns; this one matches exactly
// the entry named `path` (and, for a folder, everything inside it).
QString exactPattern(const QString &path);

// `name`, or `name (2)`, `name (3)`, … whichever doesn't exist yet in `folder`.
QString freeName(const QString &folder, const QString &name);

// The archive types Omazip opens, by MIME type and by file name, for the
// file picker. share/omazip.desktop lists the same MIME types.
QStringList mimeTypes();
QStringList fileGlobs();

// The folder name an archive extracts into: its file name without its
// archive extension (`.zip`, `.tar.gz`, `.7z`, …).
QString folderNameFor(const QString &archivePath);

} // namespace Archive
