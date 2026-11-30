#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtTest>

#include "archive.h"
#include "backend.h"
#include "filepicker.h"
#include "theme.h"
#include "translator.h"

namespace {

bool write(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

int lines(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll().count('\n') : 0;
}

// The window's item with this objectName. What a Repeater, ListView or Loader
// makes isn't a QObject child of the window, so findChild never finds it; walk
// the items instead. Popups aren't items: find those with findChild.
QQuickItem *item(QQuickItem *from, const QString &name) {
    for (auto *child : from->childItems()) {
        if (child->objectName() == name)
            return child;
        if (auto *found = item(child, name))
            return found;
    }
    return nullptr;
}

// A hyprctl that answers with response.json beside it and counts its calls.
QString fakeHyprctl(const QString &directory) {
    const QString command = directory + "/hyprctl";
    write(command, "#!/bin/bash\necho >> '" + directory.toUtf8() + "/calls'\ncat '" + directory.toUtf8()
                       + "/response.json'\n");
    QFile::setPermissions(command, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    return command;
}

QJsonObject readCatalog(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject();
}

// The placeholders in a text, sorted: %1 to %99, and the count (%n, %Ln).
QStringList placeholders(const QString &text) {
    static const QRegularExpression placeholder("%L?(?:[1-9][0-9]?|n)");
    QStringList found;
    for (auto it = placeholder.globalMatch(text); it.hasNext();)
        found << it.next().captured();
    found.sort();
    return found;
}

// Every text the sources hand to qsTr() or tr(), and whether a call passes it
// a count. It walks the code a token at a time, so a string never hides a
// comment or the other way round, C++'s adjacent literals join, and QML's
// single quotes count. A text that isn't a literal can't be in a catalog.
QMap<QString, bool> translatables(const QString &folder, QStringList *problems) {
    QMap<QString, bool> found;
    for (const QFileInfo &info : QDir(folder).entryInfoList({"*.qml", "*.js", "*.cpp", "*.h"}, QDir::Files)) {
        QFile file(info.filePath());
        if (!file.open(QIODevice::ReadOnly))
            continue;
        const QString code = QString::fromUtf8(file.readAll());
        qsizetype i = 0;
        auto literal = [&](QString *text) {
            const QChar quote = code[i++];
            for (; i < code.size() && code[i] != quote; ++i) {
                if (code[i] == '\\' && i + 1 < code.size()) {
                    const QChar escaped = code[++i];
                    const int digits = escaped == 'u' ? 4 : escaped == 'x' ? 2 : 0;
                    bool hex = false;
                    const ushort unit = code.mid(i + 1, digits).toUShort(&hex, 16);
                    if (digits && hex) {
                        *text += QChar(unit);
                        i += digits;
                    } else {
                        *text += escaped == 'n' ? QChar('\n') : escaped == 't' ? QChar('\t') : escaped;
                    }
                } else {
                    *text += code[i];
                }
            }
            ++i;
        };
        auto skipSpace = [&] {
            while (i < code.size() && code[i].isSpace())
                ++i;
        };
        while (i < code.size()) {
            const QChar c = code[i];
            if (code.mid(i, 2) == "//") {
                i = code.indexOf('\n', i);
                if (i < 0)
                    break;
            } else if (code.mid(i, 2) == "/*") {
                i = code.indexOf("*/", i + 2);
                if (i < 0)
                    break;
                i += 2;
            } else if (c == '"' || c == '\'') {
                QString skipped;
                literal(&skipped);
            } else if (c.isLetter() || c == '_') {
                const qsizetype start = i;
                while (i < code.size() && (code[i].isLetterOrNumber() || code[i] == '_'))
                    ++i;
                const QString word = code.mid(start, i - start);
                skipSpace();
                if ((word != "qsTr" && word != "tr") || i >= code.size() || code[i] != '(')
                    continue;
                ++i;
                skipSpace();
                if (i >= code.size() || (code[i] != '"' && code[i] != '\'')) {
                    *problems << info.fileName() + ": not a literal: " + code.mid(start, 40);
                    continue;
                }
                QString text;
                do {
                    literal(&text);
                    skipSpace();
                } while (i < code.size() && code[i] == '"');
                // The arguments after the text, to the call's closing parenthesis.
                int depth = 0, commas = 0;
                while (i < code.size()) {
                    const QChar d = code[i];
                    if (d == '"' || d == '\'') {
                        QString skipped;
                        literal(&skipped);
                        continue;
                    }
                    if (d == '(' || d == '[' || d == '{')
                        ++depth;
                    else if ((d == ')' || d == ']' || d == '}') && depth-- == 0)
                        break;
                    else if (d == ',' && depth == 0)
                        ++commas;
                    ++i;
                }
                found[text] = found.value(text) || commas >= 2;
            } else {
                ++i;
            }
        }
    }
    return found;
}

// Answers the backend's request for an archive with whatever `next` is.
class FakePicker : public FilePicker {
public:
    QUrl next;
    int asked = 0;
    void openArchive() override {
        ++asked;
        emit openSelected(next);
    }
};

// Builds a zip in `folder` from the files under `folder`/src, with bsdtar,
// the same tool the app reads it with. `extra` goes before the names (a -s
// rewrite, say).
bool makeZip(const QString &folder, const QString &zip, const QStringList &names, const QStringList &extra = {}) {
    QProcess bsdtar;
    bsdtar.setWorkingDirectory(folder + "/src");
    bsdtar.start("bsdtar", QStringList{"--format", "zip", "-cf", folder + '/' + zip} + extra + names);
    return bsdtar.waitForFinished() && bsdtar.exitCode() == 0;
}

// A folder with a zip of three files and two folders, one of them empty, and
// names that need care: a space, a non-ASCII letter, and glob characters.
void makeSample(const QString &folder) {
    QDir(folder).mkpath("src/docs/empty");
    write(folder + "/src/a[1]*.txt", "glob\n");
    write(folder + "/src/a1.txt", "plain\n");
    write(folder + "/src/docs/naïve notes.txt", "notes notes\n");
    makeZip(folder, "sample.zip", {"a[1]*.txt", "a1.txt", "docs"});
}

// The backend for the tests: a fake picker, and a revealer that only records.
struct TestBackend {
    FakePicker *picker = new FakePicker;
    Backend backend{picker, "bsdtar"};
    QStringList revealed;
    TestBackend() {
        // A folder opened is recorded as itself; an item shown in its folder
        // as "select " and its path.
        backend.setRevealer([this](const QString &folder, const QString &item) {
            revealed << (item.isEmpty() ? folder : "select " + item);
        });
    }
};

QStringList visible(const QString &folder) {
    return QDir(folder).entryList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot, QDir::Name);
}

} // namespace

class OmazipTests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() { QQuickStyle::setStyle("Material"); }

    void parsesTheListing() {
        const auto entries = Archive::parseListing(
            "drwxr-xr-x  0 1000   1000        0 Nov 30 11:08 docs/\n"
            "-rw-r--r--  0 1000   1000       12 Nov 30 11:08 docs/naïve notes.txt\n"
            "-rw-r--r--  0 0      0        1024 Jan  1  2020 a  b.txt\n"
            "lrwxrwxrwx  0 0      0           0 Jan  1  2020 link -> a  b.txt\n"
            "-rw-r--r--  0 0      0           3 Jan  1  2020 a link to b.txt\n"
            "hrw-r--r--  0 0      0           0 Jan  1  2020 hard link to a  b.txt\n"
            "-rw-r--r--  0 0      0           1 Jan  1  2020 back\\\\slash\\nnew\\tline\\033.txt\n"
            "bsdtar: something to ignore\n");
        QCOMPARE(entries.size(), 7);
        QCOMPARE(entries[0].path, QString("docs"));
        QVERIFY(entries[0].isDir);
        QCOMPARE(entries[1].path, QString("docs/naïve notes.txt"));
        QCOMPARE(entries[1].size, 12);
        QCOMPARE(entries[2].path, QString("a  b.txt"));
        QCOMPARE(entries[2].size, 1024);
        QCOMPARE(entries[3].path, QString("link"));
        // Only a hard link's line names a target; a file may say "link to".
        QCOMPARE(entries[4].path, QString("a link to b.txt"));
        QCOMPARE(entries[5].path, QString("hard"));
        // The listing's escapes are undone, so the name matches on extraction.
        QCOMPARE(entries[6].path, QString("back\\slash\nnew\tline\x1b.txt"));
    }

    void patternsMatchOnlyThemselves() {
        QCOMPARE(Archive::exactPattern("a[1]*?.txt"), QString("a\\[1\\]\\*\\?.txt"));
        QCOMPARE(Archive::exactPattern("plain/name.txt"), QString("plain/name.txt"));
    }

    void namesNeverTakeAnExistingOne() {
        QTemporaryDir dir;
        QCOMPARE(Archive::freeName(dir.path(), "photos"), QString("photos"));
        QDir(dir.path()).mkdir("photos");
        write(dir.path() + "/photos (2)", "");
        QCOMPARE(Archive::freeName(dir.path(), "photos"), QString("photos (3)"));
        QCOMPARE(Archive::folderNameFor("/x/Photos.ZIP"), QString("Photos"));
        QCOMPARE(Archive::folderNameFor("/x/.zip"), QString("archive"));
        QCOMPARE(Archive::folderNameFor("/x/site.tar.gz"), QString("site"));
        QCOMPARE(Archive::folderNameFor("/x/site.TGZ"), QString("site"));
        QCOMPARE(Archive::folderNameFor("/x/backup.tar.zst"), QString("backup"));
        QCOMPARE(Archive::folderNameFor("/x/fonts.7z"), QString("fonts"));
        QCOMPARE(Archive::folderNameFor("/x/notes.txt.gz"), QString("notes.txt.gz"));
    }

    void listsAnArchive() {
        QTemporaryDir dir;
        makeSample(dir.path());
        TestBackend t;
        t.picker->next = QUrl::fromLocalFile(dir.path() + "/sample.zip");
        t.backend.pickArchive();
        QTRY_COMPARE(t.backend.state(), Backend::Ready);
        QCOMPARE(t.backend.archiveName(), QString("sample.zip"));
        QCOMPARE(t.backend.entries()->rowCount(), 5);
        QCOMPARE(t.backend.fileCount(), 3);
        QCOMPARE(t.backend.totalSize(), 5 + 6 + 12);
    }

    void extractsEverythingIntoANewFolderBesideIt() {
        QTemporaryDir dir;
        makeSample(dir.path());
        QFile before(dir.path() + "/sample.zip");
        QVERIFY(before.open(QIODevice::ReadOnly));
        const QByteArray original = before.readAll();
        TestBackend t;
        t.backend.open(dir.path() + "/sample.zip");
        QTRY_COMPARE(t.backend.state(), Backend::Ready);

        t.backend.extractAll();
        QTRY_COMPARE(t.backend.state(), Backend::Done);
        QCOMPARE(t.backend.extractedPath(), dir.path() + "/sample");
        QCOMPARE(t.revealed, QStringList{dir.path() + "/sample"});
        QCOMPARE(visible(dir.path() + "/sample"), (QStringList{"a1.txt", "a[1]*.txt", "docs"}));
        QVERIFY(QFileInfo(dir.path() + "/sample/docs/empty").isDir());
        QFile notes(dir.path() + "/sample/docs/naïve notes.txt");
        QVERIFY(notes.open(QIODevice::ReadOnly));
        QCOMPARE(notes.readAll(), QByteArray("notes notes\n"));

        // Again: a new folder, never into or over the first.
        t.backend.extractAll();
        QTRY_COMPARE(t.backend.state(), Backend::Done);
        QCOMPARE(t.backend.extractedName(), QString("sample (2)"));
        QCOMPARE(visible(dir.path()), (QStringList{"sample", "sample (2)", "sample.zip", "src"}));

        QFile zip(dir.path() + "/sample.zip");
        QVERIFY(zip.open(QIODevice::ReadOnly));
        QCOMPARE(zip.readAll(), original);
    }

    void extractsEveryFormatItOpens() {
        // Each built by bsdtar from the same files, and extracted all through.
        const QList<QPair<QString, QStringList>> formats{
            {"site.tar", {"--format", "ustar"}},
            {"site.tar.gz", {"--format", "ustar", "-z"}},
            {"site.tar.bz2", {"--format", "ustar", "-j"}},
            {"site.tar.xz", {"--format", "ustar", "-J"}},
            {"site.tar.zst", {"--format", "ustar", "--zstd"}},
            {"site.7z", {"--format", "7zip"}},
        };
        for (const auto &[name, options] : formats) {
            QTemporaryDir dir;
            QDir(dir.path()).mkpath("src");
            write(dir.path() + "/src/index.html", "<p>hi</p>\n");
            write(dir.path() + "/src/naïve notes.txt", "notes\n");
            QProcess bsdtar;
            bsdtar.setWorkingDirectory(dir.path() + "/src");
            bsdtar.start("bsdtar", options + QStringList{"-cf", dir.path() + '/' + name, "index.html", "naïve notes.txt"});
            QVERIFY2(bsdtar.waitForFinished() && bsdtar.exitCode() == 0, qPrintable(name));

            TestBackend t;
            t.backend.open(dir.path() + '/' + name);
            QTRY_COMPARE(t.backend.state(), Backend::Ready);
            QCOMPARE(t.backend.fileCount(), 2);
            QCOMPARE(t.backend.folderName(), QString("site"));
            t.backend.extractAll();
            QTRY_COMPARE(t.backend.state(), Backend::Done);
            QCOMPARE(t.backend.extractedPath(), dir.path() + "/site");
            QCOMPARE(visible(dir.path() + "/site"), (QStringList{"index.html", "naïve notes.txt"}));
        }
    }

    void aSingleFolderLandsAsItself() {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("src/photos");
        write(dir.path() + "/src/photos/one.jpg", "1");
        QVERIFY(makeZip(dir.path(), "holiday.zip", {"photos"}));
        TestBackend t;
        t.backend.open(dir.path() + "/holiday.zip");
        QTRY_COMPARE(t.backend.state(), Backend::Ready);
        t.backend.extractAll();
        QTRY_COMPARE(t.backend.state(), Backend::Done);
        QCOMPARE(t.backend.extractedPath(), dir.path() + "/photos");
        QVERIFY(QFileInfo::exists(dir.path() + "/photos/one.jpg"));
    }

    void extractsExactlyTheMarkedEntries() {
        QTemporaryDir dir;
        makeSample(dir.path());
        TestBackend t;
        t.backend.open(dir.path() + "/sample.zip");
        QTRY_COMPARE(t.backend.state(), Backend::Ready);
        EntryModel *entries = t.backend.entries();
        auto row = [&](const QString &path) {
            for (int i = 0; i < entries->rowCount(); ++i)
                if (entries->pathAt(i) == path)
                    return i;
            return -1;
        };

        // "a[1]*.txt" as a pattern would also match "a1.txt".
        entries->toggle(row("a[1]*.txt"));
        entries->toggle(row("docs"));
        // Inside a marked folder, so it comes along without being named.
        entries->toggle(row("docs/naïve notes.txt"));
        QCOMPARE(entries->markedPaths(), (QStringList{"a[1]*.txt", "docs"}));
        t.backend.extractMarked(-1);
        QTRY_COMPARE(t.backend.state(), Backend::Done);
        QCOMPARE(visible(t.backend.extractedPath()), (QStringList{"a[1]*.txt", "docs"}));
        QVERIFY(QFileInfo::exists(t.backend.extractedPath() + "/docs/naïve notes.txt"));

        // Nothing marked: the selected row alone.
        entries->setAllMarked(false);
        t.backend.extractMarked(row("a1.txt"));
        QTRY_COMPARE(t.backend.state(), Backend::Done);
        QCOMPARE(t.backend.extractedPath(), dir.path() + "/a1.txt");
        // A file is shown in its folder, never opened in its default app.
        QCOMPARE(t.revealed.last(), "select " + dir.path() + "/a1.txt");
    }

    void namesNeverBecomeOptions() {
        // "-P", read as an option, would let "../evil" land outside.
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("src");
        write(dir.path() + "/src/minusP", "p");
        write(dir.path() + "/src/evil", "x");
        QVERIFY(makeZip(dir.path(), "evil.zip", {"minusP", "evil"},
                        {"-s", ",^minusP$,-P,", "-s", ",^evil$,../evil,"}));
        QDir(dir.path()).mkpath("inner");
        QVERIFY(QFile::rename(dir.path() + "/evil.zip", dir.path() + "/inner/evil.zip"));

        TestBackend t;
        t.backend.open(dir.path() + "/inner/evil.zip");
        QTRY_COMPARE(t.backend.state(), Backend::Ready);
        EntryModel *entries = t.backend.entries();
        QCOMPARE(entries->pathAt(0), QString("-P"));

        // Nothing marked, "-P" selected: that entry alone, as a file.
        t.backend.extractMarked(0);
        QTRY_COMPARE(t.backend.state(), Backend::Done);
        QCOMPARE(t.backend.extractedPath(), dir.path() + "/inner/-P");
        QVERIFY(!QFileInfo::exists(dir.path() + "/evil"));

        // Everything marked: "../evil" is refused, and nothing is written.
        entries->setAllMarked(true);
        t.backend.extractMarked(-1);
        QTRY_COMPARE(t.backend.state(), Backend::Failed);
        QCOMPARE(t.backend.problem(), Backend::ExtractFailed);
        QVERIFY(!QFileInfo::exists(dir.path() + "/evil"));
        QCOMPARE(visible(dir.path() + "/inner"), (QStringList{"-P", "evil.zip"}));
    }

    void aLinkIsShownNotOpened() {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("src/real");
        QVERIFY(QFile::link("real", dir.path() + "/src/alias"));
        QVERIFY(makeZip(dir.path(), "link.zip", {"alias"}));
        TestBackend t;
        t.backend.open(dir.path() + "/link.zip");
        QTRY_COMPARE(t.backend.state(), Backend::Ready);
        t.backend.extractAll();
        QTRY_COMPARE(t.backend.state(), Backend::Done);
        QCOMPARE(t.revealed, QStringList{"select " + dir.path() + "/alias"});
    }

    void refusesWhatWontFit() {
        // A fake bsdtar whose listing claims an exabyte.
        QTemporaryDir dir;
        const QString tool = dir.path() + "/bsdtar";
        write(tool, "#!/bin/sh\n"
                    "echo '-rw-r--r--  0 0      0  1000000000000000000 Jan  1  2020 huge.bin'\n");
        QVERIFY(QFile::setPermissions(tool, QFile::permissions(tool) | QFile::ExeOwner));
        write(dir.path() + "/huge.zip", "");
        Backend backend(new FakePicker, tool);
        backend.setRevealer([](const QString &, const QString &) {});
        backend.open(dir.path() + "/huge.zip");
        QTRY_COMPARE(backend.state(), Backend::Ready);
        backend.extractAll();
        QCOMPARE(backend.state(), Backend::Failed);
        QCOMPARE(backend.problem(), Backend::NoSpace);
        QCOMPARE(visible(dir.path()), (QStringList{"bsdtar", "huge.zip"}));
    }

    void refusesNamesThatReachOutside() {
        QTemporaryDir dir;
        QDir(dir.path()).mkpath("src");
        write(dir.path() + "/src/evil", "x");
        write(dir.path() + "/src/fine", "y");
        QVERIFY(makeZip(dir.path(), "evil.zip", {"fine", "evil"}, {"-s", ",^evil$,../evil,"}));
        QDir(dir.path()).mkpath("inner");
        QVERIFY(QFile::rename(dir.path() + "/evil.zip", dir.path() + "/inner/evil.zip"));

        TestBackend t;
        t.backend.open(dir.path() + "/inner/evil.zip");
        QTRY_COMPARE(t.backend.state(), Backend::Ready);
        t.backend.extractAll();
        QTRY_COMPARE(t.backend.state(), Backend::Failed);
        QCOMPARE(t.backend.problem(), Backend::ExtractFailed);
        QVERIFY(t.backend.detail().contains(".."));
        // Nothing half-done is left, inside or outside.
        QCOMPARE(visible(dir.path() + "/inner"), QStringList{"evil.zip"});
        QCOMPARE(visible(dir.path()), (QStringList{"inner", "src"}));
        QVERIFY(t.revealed.isEmpty());
    }

    void saysWhatsWrong() {
        QTemporaryDir dir;
        write(dir.path() + "/notes.zip", "not a zip at all, just words");
        {
            TestBackend t;
            t.backend.open(dir.path() + "/notes.zip");
            QTRY_COMPARE(t.backend.state(), Backend::Failed);
            QCOMPARE(t.backend.problem(), Backend::Unreadable);
        }
        {
            TestBackend t;
            t.backend.open(dir.path() + "/missing.zip");
            QCOMPARE(t.backend.state(), Backend::Failed);
            QCOMPARE(t.backend.problem(), Backend::NotFound);
        }
        {
            Backend backend(new FakePicker, dir.path() + "/no-such-bsdtar");
            backend.open(dir.path() + "/notes.zip");
            QTRY_COMPARE(backend.state(), Backend::Failed);
            QCOMPARE(backend.problem(), Backend::ToolMissing);
        }
    }

    void reportsAFolderItCantWriteIn() {
        QTemporaryDir dir;
        makeSample(dir.path());
        QDir(dir.path()).mkdir("locked");
        QVERIFY(QFile::copy(dir.path() + "/sample.zip", dir.path() + "/locked/sample.zip"));
        QFile::setPermissions(dir.path() + "/locked", QFile::ReadOwner | QFile::ExeOwner);
        TestBackend t;
        t.backend.open(dir.path() + "/locked/sample.zip");
        QTRY_COMPARE(t.backend.state(), Backend::Ready);
        t.backend.extractAll();
        QCOMPARE(t.backend.state(), Backend::Failed);
        QCOMPARE(t.backend.problem(), Backend::FolderReadOnly);
        // Failing to extract keeps the listing, and Escape goes back to it.
        t.backend.dismiss();
        QCOMPARE(t.backend.state(), Backend::Ready);
        QFile::setPermissions(dir.path() + "/locked", QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }

    void themeFallsBack() {
        QTemporaryDir dir;
        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#FFD60A"));
        QCOMPARE(theme.accentForeground(), QColor("black"));
        QVERIFY(!theme.light());
        QCOMPARE(theme.radius(), 0);
    }

    void themeReadsThePalette() {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkpath("theme"));
        QVERIFY(write(dir.path() + "/theme/colors.toml", "mode = \"light\"\n"
                                                         "theme_type = \"dark\"\n"
                                                         "accent = \"#112233\"\n"
                                                         "bg = #fafafa # paper\n"
                                                         "foreground = '#202020'\n"
                                                         "color1 = \"#aa0000\"\n"));

        Theme theme(dir.path());
        QCOMPARE(theme.accent(), QColor("#112233"));
        QCOMPARE(theme.accentForeground(), QColor("white"));
        QCOMPARE(theme.background(), QColor("#fafafa"));
        QCOMPARE(theme.foreground(), QColor("#202020"));
        QCOMPARE(theme.colors().value("red").value<QColor>(), QColor("#aa0000"));
        QVERIFY(theme.light());
    }

    void themeAsksHyprlandAgainOnlyWhenItReloads() {
        // The fake Hyprland lives outside the theme directory, whose changes
        // the Theme also follows.
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));

        // Once on start, and once more when the event socket connects.
        Theme theme(dir.path(), nullptr, command, events.fullServerName());
        QTRY_VERIFY(events.hasPendingConnections());
        QLocalSocket *hyprland = events.nextPendingConnection();
        QTRY_COMPARE(lines(hypr.filePath("calls")), 2);
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":10}"));
        QTest::qWait(300);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        // Events arrive in pieces; only a whole configreloaded line counts.
        hyprland->write("activewindow>>kitty,~\nconfigrel");
        hyprland->flush();
        QTest::qWait(100);
        QCOMPARE(lines(hypr.filePath("calls")), 2);
        hyprland->write("oaded>>\n");
        QTRY_COMPARE(theme.radius(), 10);
        QCOMPARE(lines(hypr.filePath("calls")), 3);
    }

    void themeReachesHyprlandOnceItListens() {
        QTemporaryDir dir, hypr;
        const QString command = fakeHyprctl(hypr.path());
        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":4}"));
        Theme theme(dir.path(), nullptr, command, hypr.filePath("events.sock"));
        QTRY_COMPARE(theme.radius(), 4);

        QVERIFY(write(hypr.filePath("response.json"), "{\"int\":8}"));
        QLocalServer events;
        QVERIFY(events.listen(hypr.filePath("events.sock")));
        QTRY_VERIFY_WITH_TIMEOUT(events.hasPendingConnections(), 5000);
        QTRY_COMPARE(theme.radius(), 8);
    }

    void translatorFallsBackToEnglish() {
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("en"));
        QVERIFY(translator.translate("Main", "Save").isNull());
    }

    void translatorFollowsTheLanguageFile() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "pt-BR\n"));
        QVERIFY(write(dir.path() + "/pt.json", R"({"Save": "Guardar", "Open": "Abrir"})"));
        QVERIFY(write(dir.path() + "/pt-BR.json", R"({"Save": "Salvar"})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.language(), QString("pt-BR"));
        QCOMPARE(translator.translate("Main", "Save"), QString("Salvar"));
        QCOMPARE(translator.translate("Main", "Open"), QString("Abrir"));
        QVERIFY(translator.translate("Main", "Quit").isNull());
    }

    void translatorSeesAFirstPick() {
        // Before the first pick there is no ~/.config/omarchy to watch.
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/da.json", R"({"Save": "Gem"})"));
        Translator translator(dir.path() + "/omarchy/language", dir.path());
        QVERIFY(QDir(dir.path()).mkpath("omarchy"));
        QVERIFY(write(dir.path() + "/omarchy/language", "da\n"));
        QTRY_COMPARE(translator.translate("Main", "Save"), QString("Gem"));
    }

    void translatorPicksPluralForms() {
        QTemporaryDir dir;
        QVERIFY(write(dir.path() + "/language", "ru\n"));
        QVERIFY(write(dir.path() + "/en.json", R"({"%n clips": {"one": "%n clip", "other": "%n clips"},
                                                   "%n files": {"one": "%n file", "other": "%n files"}})"));
        QVERIFY(write(dir.path() + "/ru.json", R"({"%n clips": {"one": "%n клип", "few": "%n клипа", "many": "%n клипов", "other": "%n клипа"}})"));

        Translator translator(dir.path() + "/language", dir.path());
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 21), QString("%n клип"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 22), QString("%n клипа"));
        QCOMPARE(translator.translate("Main", "%n clips", nullptr, 25), QString("%n клипов"));
        // An untranslated counted string falls back to English, with English rules.
        QCOMPARE(translator.translate("Main", "%n files", nullptr, 21), QString("%n files"));
    }

    void englishCatalogListsEveryString() {
        // en.json is what translators work from: every text the sources
        // translate is in it, as itself or, when counted, as its English
        // plural forms, and nothing else is.
        const QString sources = QFileInfo(QFINDTESTDATA("../src/Main.qml")).absolutePath();
        QStringList problems;
        const QMap<QString, bool> used = translatables(sources, &problems);
        const QJsonObject english = readCatalog(sources + "/i18n/en.json");
        for (auto it = used.begin(); it != used.end(); ++it) {
            const QJsonValue value = english.value(it.key());
            if (value.isUndefined())
                problems << "missing from en.json: " + it.key();
            else if (it.value() && (value.toObject().keys() != QStringList{"one", "other"}
                                    || value.toObject().value("other").toString() != it.key()))
                problems << "counted, so needs its one and other forms: " + it.key();
            else if (!it.value() && value.toString() != it.key())
                problems << "should be itself: " + it.key();
        }
        for (const QString &key : english.keys())
            if (!used.contains(key))
                problems << "in en.json but no source translates it: " + key;
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void catalogsMatchTheEnglishOne() {
        // A catalog may lack a string (it shows in English meanwhile), but what
        // it has translates something in en.json, with the same placeholders,
        // and a counted string has every form its language uses.
        const QString folder = QFileInfo(QFINDTESTDATA("../src/i18n/en.json")).absolutePath();
        const QJsonObject english = readCatalog(folder + "/en.json");
        QStringList problems;
        for (const QFileInfo &file : QDir(folder).entryInfoList({"*.json"}, QDir::Files)) {
            const QString code = file.completeBaseName();
            const QJsonObject catalog = readCatalog(file.filePath());
            if (catalog.isEmpty())
                problems << code + ": not a JSON object, or empty";
            // Some languages reach a form only at a million ("many" in French).
            QSet<QString> categories{"other", Translator::pluralCategory(code, 1000000)};
            for (long long n = 0; n <= 1000; ++n)
                categories << Translator::pluralCategory(code, n);
            for (auto it = catalog.begin(); it != catalog.end(); ++it) {
                const QString where = code + ": " + it.key() + ": ";
                const QJsonValue source = english.value(it.key());
                if (source.isUndefined()) {
                    problems << where + "not in en.json";
                } else if (source.isString()) {
                    if (!it.value().isString() || it.value().toString().isEmpty())
                        problems << where + "needs a translation";
                    else if (placeholders(it.value().toString()) != placeholders(it.key()))
                        problems << where + "has other placeholders than the English";
                } else {
                    const QJsonObject forms = it.value().toObject();
                    const QStringList wanted = placeholders(source.toObject().value("other").toString());
                    for (const QString &category : categories)
                        if (forms.value(category).toString().isEmpty())
                            problems << where + "needs its " + category + " form";
                    // A form other than "other" may say its number in words.
                    for (auto form = forms.begin(); form != forms.end(); ++form) {
                        const QStringList has = placeholders(form.value().toString());
                        QStringList needed = wanted;
                        if (form.key() != "other")
                            needed.removeIf([&](const QString &p) { return p.endsWith('n') && !has.contains(p); });
                        if (has != needed)
                            problems << where + form.key() + " has other placeholders than the English";
                    }
                }
            }
        }
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join('\n')));
    }

    void windowLoadsAndAnswersTheKeyboard() {
        // A temp language and theme, so the test never depends on the desktop's.
        QTemporaryDir dir;
        Translator translator(dir.path() + "/language");
        QCoreApplication::installTranslator(&translator);
        Theme theme(dir.path());
        QTemporaryDir zips;
        makeSample(zips.path());
        registerQmlTypes();
        TestBackend t;
        Backend &backend = t.backend;

        QQmlApplicationEngine engine;
        QStringList warnings;
        connect(&engine, &QQmlEngine::warnings, this, [&](const QList<QQmlError> &errors) {
            for (const auto &error : errors)
                warnings << error.toString();
        });
        engine.rootContext()->setContextProperty("translator", &translator);
        engine.rootContext()->setContextProperty("theme", &theme);
        engine.rootContext()->setContextProperty("backend", &backend);
        engine.load(QUrl("qrc:/Main.qml"));
        QVERIFY(!engine.rootObjects().isEmpty());
        auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        window->requestActivate();
        QVERIFY(QTest::qWaitForWindowActive(window));

        // O asks for an archive, and the listing follows.
        t.picker->next = QUrl::fromLocalFile(zips.path() + "/sample.zip");
        QTest::keyClick(window, Qt::Key_O);
        QCOMPARE(t.picker->asked, 1);
        QTRY_COMPARE(backend.state(), Backend::Ready);
        auto *summary = item(window->contentItem(), "summary");
        QVERIFY(summary);
        QVERIFY(summary->property("text").toString().startsWith("3 files"));

        // X marks the selected row and moves on; A marks the rest.
        auto *status = item(window->contentItem(), "status");
        QTest::keyClick(window, Qt::Key_X);
        QCOMPARE(backend.entries()->markedCount(), 1);
        QCOMPARE(status->property("text").toString(), QString("1 marked"));
        QTest::keyClick(window, Qt::Key_A);
        QCOMPARE(backend.entries()->markedCount(), 5);
        QTest::keyClick(window, Qt::Key_A);
        QCOMPARE(backend.entries()->markedCount(), 0);

        // Space extracts everything, and the bar says where it went.
        QTest::keyClick(window, Qt::Key_Space);
        QTRY_COMPARE(backend.state(), Backend::Done);
        QCOMPARE(status->property("text").toString(), QString("Extracted to sample"));
        QCOMPARE(t.revealed, QStringList{zips.path() + "/sample"});

        // The highlighted caption reads on the accent: black on the fallback yellow.
        auto *button = item(window->contentItem(), "extractAll");
        QVERIFY(button);
        QTest::keyClick(window, Qt::Key_Escape);
        QCOMPARE(backend.state(), Backend::Ready);
        QCOMPARE(button->property("contentItem").value<QQuickItem *>()->property("color").value<QColor>(),
                 theme.accentForeground());

        auto *help = window->findChild<QObject *>("help");
        QTest::keyClick(window, '?');
        QTRY_VERIFY(help->property("opened").toBool());
        // A Material popup animates out: `opened` drops at once, `visible` after.
        QTest::keyClick(window, Qt::Key_Escape);
        QTRY_VERIFY(!help->property("visible").toBool());

        QVERIFY2(warnings.isEmpty(), qPrintable(warnings.join('\n')));
        QCoreApplication::removeTranslator(&translator);
    }
};

QTEST_MAIN(OmazipTests)
#include "omazip_tests.moc"
