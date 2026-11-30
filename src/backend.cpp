#include "backend.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QQmlEngine>
#include <QRandomGenerator>
#include <QStorageInfo>

#include "portalfilepicker.h"

namespace {

QProcessEnvironment toolEnvironment() {
    // The listing's columns and dates are parsed, so they must not follow the
    // user's locale, while names stay UTF-8.
    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("LC_ALL"), QStringLiteral("C.UTF-8"));
    return environment;
}

QProcess *startTool(QObject *parent, const QString &program, const QStringList &arguments) {
    auto *process = new QProcess(parent);
    process->setProcessEnvironment(toolEnvironment());
    // A password-protected archive would wait forever for a passphrase on stdin.
    process->setStandardInputFile(QProcess::nullDevice());
    process->start(program, arguments);
    return process;
}

// Asks the file manager to show `item` selected in `folder`, and opens just
// the folder when no file manager answers.
void showInFileManager(const QString &folder, const QString &item) {
    if (item.isEmpty()) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
        return;
    }
    QDBusMessage call = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.FileManager1"), QStringLiteral("/org/freedesktop/FileManager1"),
        QStringLiteral("org.freedesktop.FileManager1"), QStringLiteral("ShowItems"));
    call << QStringList{QUrl::fromLocalFile(item).toString()} << QString();
    auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(call));
    QObject::connect(watcher, &QDBusPendingCallWatcher::finished, watcher, [folder](QDBusPendingCallWatcher *w) {
        if (w->isError())
            QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
        w->deleteLater();
    });
}

} // namespace

void registerQmlTypes() {
    qmlRegisterUncreatableType<Backend>("Omazip", 1, 0, "Backend", QStringLiteral("Backend is set up in C++"));
    qmlRegisterUncreatableType<EntryModel>("Omazip", 1, 0, "EntryModel", QStringLiteral("EntryModel belongs to Backend"));
}

Backend::Backend(QObject *parent) : Backend(new PortalFilePicker(), QStringLiteral("bsdtar"), parent) {}

Backend::Backend(FilePicker *picker, const QString &bsdtar, QObject *parent)
    : QObject(parent), m_picker(picker), m_bsdtar(bsdtar),
      m_reveal(showInFileManager) {
    m_picker->setParent(this);
    connect(m_picker, &FilePicker::openSelected, this, [this](const QUrl &url) { open(url.toString()); });
    connect(m_picker, &FilePicker::failed, this,
            [this](const QString &message) { setState(m_archivePath.isEmpty() ? Failed : m_state, PickerFailed, message); });
}

Backend::~Backend() {
    stopProcess();
}

QString Backend::archiveName() const {
    return QFileInfo(m_archivePath).fileName();
}

QString Backend::folderName() const {
    return m_archivePath.isEmpty() ? QString() : Archive::folderNameFor(m_archivePath);
}

int Backend::fileCount() const {
    int count = 0;
    for (const Archive::Entry &entry : m_entries.entries())
        count += entry.isDir ? 0 : 1;
    return count;
}

qint64 Backend::totalSize() const {
    qint64 total = 0;
    for (const Archive::Entry &entry : m_entries.entries())
        total += entry.size;
    return total;
}

QString Backend::extractedName() const {
    return QFileInfo(m_extractedPath).fileName();
}

void Backend::setState(State state, Problem problem, const QString &detail) {
    m_state = state;
    m_problem = problem;
    m_detail = detail;
    emit stateChanged();
}

QString Backend::toolError() const {
    // bsdtar's last lines say what failed; the first ones may only be warnings.
    const QStringList lines = QString::fromUtf8(m_process->readAllStandardError()).trimmed().split('\n');
    return lines.mid(qMax(0, lines.size() - 3)).join('\n').trimmed();
}

void Backend::open(const QString &pathOrUrl) {
    if (m_state == Extracting || pathOrUrl.isEmpty())
        return;
    const QUrl url(pathOrUrl);
    const QString path = QFileInfo(url.isLocalFile() ? url.toLocalFile() : pathOrUrl).absoluteFilePath();

    stopProcess();
    m_archivePath = path;
    m_extractedPath.clear();
    m_entries.setEntries({});
    emit archiveChanged();

    if (!QFileInfo(path).isFile()) {
        setState(Failed, NotFound, path);
        return;
    }
    setState(Listing);

    QProcess *process = startTool(this, m_bsdtar, {QStringLiteral("-tvf"), path});
    m_process = process;
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart || m_process != process)
            return;
        process->deleteLater();
        setState(Failed, ToolMissing, m_bsdtar);
    });
    connect(process, &QProcess::finished, this, [this, process](int exitCode, QProcess::ExitStatus status) {
        process->deleteLater();
        if (m_process != process)
            return;
        if (status != QProcess::NormalExit || exitCode != 0) {
            setState(Failed, Unreadable, toolError());
            return;
        }
        m_entries.setEntries(Archive::parseListing(QString::fromUtf8(process->readAllStandardOutput())));
        emit archiveChanged();
        setState(Ready);
    });
}

void Backend::pickArchive() {
    if (m_state != Extracting)
        m_picker->openArchive();
}

void Backend::extractAll() {
    if (m_state == Ready || m_state == Done)
        extract({});
}

void Backend::extractMarked(int currentRow) {
    if (m_state != Ready && m_state != Done)
        return;
    QStringList paths = m_entries.markedPaths();
    if (paths.isEmpty() && !m_entries.pathAt(currentRow).isEmpty())
        paths << m_entries.pathAt(currentRow);
    if (!paths.isEmpty())
        extract(paths);
}

void Backend::extract(const QStringList &paths) {
    const QString folder = QFileInfo(m_archivePath).absolutePath();
    // The listing says how much will be written; a full disk is better said
    // up front than found halfway through.
    qint64 needed = 0;
    for (const Archive::Entry &entry : m_entries.entries()) {
        bool wanted = paths.isEmpty();
        for (const QString &path : paths)
            wanted = wanted || entry.path == path || entry.path.startsWith(path + '/');
        needed += wanted ? entry.size : 0;
    }
    const QStorageInfo storage(folder);
    if (storage.isValid() && storage.bytesAvailable() >= 0 && needed > storage.bytesAvailable()) {
        setState(Failed, NoSpace, folder);
        return;
    }
    // Hidden, and named so it can't collide with anything the user has; mkdir
    // (unlike QTemporaryDir) leaves it with the umask's usual permissions.
    const QString staging = folder + QStringLiteral("/.omazip-%1").arg(QRandomGenerator::global()->generate(), 8, 16, QChar('0'));
    if (!QDir().mkdir(staging)) {
        setState(Failed, FolderReadOnly, folder);
        return;
    }
    m_stagingPath = staging;
    m_extractedPath.clear();
    m_busy = std::make_unique<QEventLoopLocker>();
    setState(Extracting);

    QStringList arguments{QStringLiteral("-xf"), m_archivePath, QStringLiteral("-C"), staging};
    // Names come from the archive. Without "--", one called "-P" would be read
    // as an option, switching off bsdtar's refusal of "../" and absolute paths.
    if (!paths.isEmpty())
        arguments << QStringLiteral("--");
    for (const QString &path : paths)
        arguments << Archive::exactPattern(path);
    QProcess *process = startTool(this, m_bsdtar, arguments);
    m_process = process;
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart || m_process != process)
            return;
        process->deleteLater();
        QDir(m_stagingPath).removeRecursively();
        m_stagingPath.clear();
        m_busy.reset();
        setState(Failed, ToolMissing, m_bsdtar);
    });
    connect(process, &QProcess::finished, this, [this, process](int exitCode, QProcess::ExitStatus status) {
        process->deleteLater();
        if (m_process == process)
            finishExtraction(exitCode, status);
    });
}

void Backend::finishExtraction(int exitCode, QProcess::ExitStatus status) {
    const QString staging = m_stagingPath;
    m_stagingPath.clear();
    const QString error = toolError();
    auto fail = [&](Problem problem, const QString &detail) {
        QDir(staging).removeRecursively();
        m_busy.reset();
        setState(Failed, problem, detail);
    };
    // Anything bsdtar refused (a name reaching outside the folder, a bad
    // passphrase, a damaged entry) fails the whole extraction rather than
    // leaving a folder that is quietly missing files.
    if (status != QProcess::NormalExit || exitCode != 0) {
        fail(ExtractFailed, error);
        return;
    }

    // One folder or file at the top lands beside the archive as itself, so a
    // zip of "photos/" doesn't become "photos/photos/". Anything else goes
    // into a folder named after the archive.
    const QString folder = QFileInfo(m_archivePath).absolutePath();
    const QStringList top = QDir(staging).entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    QString from = staging;
    QString name = Archive::folderNameFor(m_archivePath);
    if (top.size() == 1) {
        from = staging + '/' + top.first();
        name = top.first();
    }
    const QString target = folder + '/' + Archive::freeName(folder, name);
    if (!QDir().rename(from, target)) {
        fail(FolderReadOnly, folder);
        return;
    }
    if (from != staging)
        QDir(staging).removeRecursively();

    m_extractedPath = target;
    m_busy.reset();
    setState(Done);
    show(target);
}

void Backend::show(const QString &path) {
    // Only a real folder is opened. A file, or a link the archive chose, is
    // shown in its folder instead: opening it would run its default app on
    // content the archive's author picked, without the user asking.
    const QFileInfo info(path);
    if (info.isDir() && !info.isSymLink())
        m_reveal(path, QString());
    else
        m_reveal(info.absolutePath(), path);
}

void Backend::cancel() {
    if (m_state != Extracting)
        return;
    stopProcess();
    m_busy.reset();
    setState(Ready);
}

void Backend::reveal() {
    const QFileInfo info(m_extractedPath);
    if (!m_extractedPath.isEmpty() && (info.exists() || info.isSymLink()))
        show(m_extractedPath);
}

void Backend::dismiss() {
    if (m_state == Extracting || m_state == Listing)
        return;
    if (!m_entries.entries().isEmpty())
        setState(Ready);
    else if (m_archivePath.isEmpty())
        setState(Empty);
}

void Backend::stopProcess() {
    if (m_process) {
        QProcess *process = m_process;
        m_process = nullptr;
        process->disconnect(this);
        process->kill();
        process->waitForFinished(1000);
        process->deleteLater();
    }
    if (!m_stagingPath.isEmpty()) {
        QDir(m_stagingPath).removeRecursively();
        m_stagingPath.clear();
    }
}
