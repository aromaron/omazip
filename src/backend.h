#pragma once

#include <QEventLoopLocker>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QUrl>
#include <functional>
#include <memory>

#include "entrymodel.h"

class FilePicker;

// Makes Backend's states and problems readable in QML as Backend.Ready etc.,
// under `import Omazip`.
void registerQmlTypes();

// Lists a zip archive and extracts it, all of it or the marked entries, into a
// new folder beside it, through bsdtar. It never touches the archive itself,
// and never writes over anything: extraction lands in a hidden folder first,
// and only a finished one is renamed into place.
class Backend : public QObject {
    Q_OBJECT
    Q_PROPERTY(State state READ state NOTIFY stateChanged)
    Q_PROPERTY(QString archivePath READ archivePath NOTIFY archiveChanged)
    Q_PROPERTY(QString archiveName READ archiveName NOTIFY archiveChanged)
    Q_PROPERTY(QString folderName READ folderName NOTIFY archiveChanged)
    Q_PROPERTY(EntryModel *entries READ entries CONSTANT)
    Q_PROPERTY(int fileCount READ fileCount NOTIFY archiveChanged)
    Q_PROPERTY(qint64 totalSize READ totalSize NOTIFY archiveChanged)
    Q_PROPERTY(QString extractedPath READ extractedPath NOTIFY stateChanged)
    Q_PROPERTY(QString extractedName READ extractedName NOTIFY stateChanged)
    Q_PROPERTY(Problem problem READ problem NOTIFY stateChanged)
    Q_PROPERTY(QString detail READ detail NOTIFY stateChanged)

public:
    enum State { Empty, Listing, Ready, Extracting, Done, Failed };
    Q_ENUM(State)
    // What went wrong, so the window can say it in the user's language; the
    // detail is the tool's own words, which can't be translated.
    enum Problem { NoProblem, ToolMissing, NotFound, Unreadable, FolderReadOnly, NoSpace, ExtractFailed, PickerFailed };
    Q_ENUM(Problem)

    explicit Backend(QObject *parent = nullptr);
    // Takes ownership of the picker. `bsdtar` is the command to run.
    Backend(FilePicker *picker, const QString &bsdtar, QObject *parent = nullptr);
    ~Backend() override;

    State state() const { return m_state; }
    QString archivePath() const { return m_archivePath; }
    QString archiveName() const;
    QString folderName() const;
    EntryModel *entries() { return &m_entries; }
    int fileCount() const;
    qint64 totalSize() const;
    QString extractedPath() const { return m_extractedPath; }
    QString extractedName() const;
    Problem problem() const { return m_problem; }
    QString detail() const { return m_detail; }

    // What shows the result: `folder` opened, with `item` selected in it when
    // the result is a file. Tests replace it so no file manager pops up.
    using Revealer = std::function<void(const QString &folder, const QString &item)>;
    void setRevealer(Revealer revealer) { m_reveal = std::move(revealer); }

    Q_INVOKABLE void open(const QString &pathOrUrl);
    Q_INVOKABLE void pickArchive();
    Q_INVOKABLE void extractAll();
    // The marked entries, or the one at `currentRow` when none are marked.
    Q_INVOKABLE void extractMarked(int currentRow);
    Q_INVOKABLE void cancel();
    Q_INVOKABLE void reveal();
    // Back to the listing after a finished or failed extraction.
    Q_INVOKABLE void dismiss();

signals:
    void stateChanged();
    void archiveChanged();

private:
    void setState(State state, Problem problem = NoProblem, const QString &detail = QString());
    void extract(const QStringList &paths);
    void finishExtraction(int exitCode, QProcess::ExitStatus status);
    void stopProcess();
    QString toolError() const;

    FilePicker *m_picker;
    QString m_bsdtar;
    void show(const QString &path);

    Revealer m_reveal;

    State m_state = Empty;
    Problem m_problem = NoProblem;
    QString m_detail;
    QString m_archivePath;
    EntryModel m_entries;
    QString m_extractedPath;

    QPointer<QProcess> m_process;
    QString m_stagingPath;
    // Keeps the app running, windowless, until an extraction is done.
    std::unique_ptr<QEventLoopLocker> m_busy;
};
