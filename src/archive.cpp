#include "archive.h"

#include <QFileInfo>
#include <QRegularExpression>

namespace Archive {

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
        } else if (mode.startsWith('h') || path.contains(QStringLiteral(" link to "))) {
            const qsizetype link = path.lastIndexOf(QStringLiteral(" link to "));
            if (link > 0)
                path.truncate(link);
        }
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

QString folderNameFor(const QString &archivePath) {
    QString name = QFileInfo(archivePath).fileName();
    if (name.endsWith(QStringLiteral(".zip"), Qt::CaseInsensitive))
        name.chop(4);
    // A file called just ".zip" still needs a folder name.
    return name.isEmpty() ? QStringLiteral("archive") : name;
}

} // namespace Archive
