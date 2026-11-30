#include "archive.h"

#include <QFileInfo>
#include <QRegularExpression>

namespace Archive {

namespace {

// bsdtar's listing escapes what it can't print: a backslash as "\\", control
// characters as "\n", "\t" and the like, and anything else as "\" and three
// octal digits per byte. The name it matches when extracting is the raw one.
QString unescape(const QString &listed) {
    const QByteArray in = listed.toUtf8();
    QByteArray out;
    out.reserve(in.size());
    for (qsizetype i = 0; i < in.size(); ++i) {
        if (in[i] != '\\' || i + 1 >= in.size()) {
            out += in[i];
            continue;
        }
        const char next = in[i + 1];
        const char *simple = "\\\\a\ab\bf\fn\nr\rt\tv\v";
        bool done = false;
        for (const char *p = simple; *p; p += 2) {
            if (next == p[0]) {
                out += p[1];
                ++i;
                done = true;
                break;
            }
        }
        if (done)
            continue;
        auto octal = [](char c) { return c >= '0' && c <= '7'; };
        if (i + 3 < in.size() && octal(in[i + 1]) && octal(in[i + 2]) && octal(in[i + 3])) {
            out += char(((in[i + 1] - '0') << 6) | ((in[i + 2] - '0') << 3) | (in[i + 3] - '0'));
            i += 3;
            continue;
        }
        out += in[i];
    }
    return QString::fromUtf8(out);
}

} // namespace

QList<Entry> parseListing(const QString &output) {
    // mode, links, owner, group, size, month day time-or-year, name.
    static const QRegularExpression line(
        QStringLiteral("^(\\S{10})\\s+\\d+\\s+\\S+\\s+\\S+\\s+(\\d+)\\s+\\S+\\s+\\d+\\s+\\S+\\s(.+)$"));
    QList<Entry> entries;
    for (const QString &text : output.split('\n', Qt::SkipEmptyParts)) {
        const QRegularExpressionMatch match = line.match(text);
        if (!match.hasMatch())
            continue;
        const QString mode = match.captured(1);
        QString path = match.captured(3);
        // A link's line ends in its target, which isn't part of the name.
        if (mode.startsWith('l')) {
            const qsizetype arrow = path.lastIndexOf(QStringLiteral(" -> "));
            if (arrow > 0)
                path.truncate(arrow);
        } else if (mode.startsWith('h')) {
            // Only a hard link's line ends in " link to <target>"; an ordinary
            // file may have those words in its name.
            const qsizetype link = path.lastIndexOf(QStringLiteral(" link to "));
            if (link > 0)
                path.truncate(link);
        }
        path = unescape(path);
        Entry entry;
        entry.isDir = mode.startsWith('d') || path.endsWith('/');
        while (path.endsWith('/'))
            path.chop(1);
        if (path.isEmpty() || path == QStringLiteral("."))
            continue;
        entry.path = path;
        entry.size = entry.isDir ? 0 : match.captured(2).toLongLong();
        entries << entry;
    }
    return entries;
}

QString exactPattern(const QString &path) {
    QString pattern;
    pattern.reserve(path.size() * 2);
    for (const QChar c : path) {
        if (c == '*' || c == '?' || c == '[' || c == ']' || c == '\\')
            pattern += '\\';
        pattern += c;
    }
    return pattern;
}

QString freeName(const QString &folder, const QString &name) {
    auto taken = [&](const QString &candidate) {
        const QFileInfo info(folder + '/' + candidate);
        return info.exists() || info.isSymLink();
    };
    if (!taken(name))
        return name;
    for (int n = 2;; ++n) {
        const QString candidate = QStringLiteral("%1 (%2)").arg(name).arg(n);
        if (!taken(candidate))
            return candidate;
    }
}

namespace {

// Longest first, so ".tar.gz" goes before ".gz" could ever match.
const QStringList extensions{
    QStringLiteral(".tar.bz2"), QStringLiteral(".tar.zst"), QStringLiteral(".tar.gz"),
    QStringLiteral(".tar.xz"), QStringLiteral(".tbz2"), QStringLiteral(".tzst"),
    QStringLiteral(".tar"), QStringLiteral(".tgz"), QStringLiteral(".txz"),
    QStringLiteral(".zip"), QStringLiteral(".rar"), QStringLiteral(".7z"),
};

} // namespace

QStringList mimeTypes() {
    return {
        QStringLiteral("application/zip"),
        QStringLiteral("application/x-zip-compressed"),
        QStringLiteral("application/x-tar"),
        QStringLiteral("application/x-compressed-tar"),
        QStringLiteral("application/x-bzip2-compressed-tar"),
        QStringLiteral("application/x-xz-compressed-tar"),
        QStringLiteral("application/x-zstd-compressed-tar"),
        QStringLiteral("application/x-7z-compressed"),
        QStringLiteral("application/vnd.rar"),
    };
}

QStringList fileGlobs() {
    QStringList globs;
    for (const QString &extension : extensions)
        globs << '*' + extension;
    return globs;
}

QString folderNameFor(const QString &archivePath) {
    QString name = QFileInfo(archivePath).fileName();
    for (const QString &extension : extensions) {
        if (name.endsWith(extension, Qt::CaseInsensitive)) {
            name.chop(extension.size());
            break;
        }
    }
    // A file called just ".zip" still needs a folder name.
    return name.isEmpty() ? QStringLiteral("archive") : name;
}

} // namespace Archive
