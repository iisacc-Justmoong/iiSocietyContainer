#include "FileActions.h"
#include "src/AsyncResult.h"
#include "FileOperations.h"
#include <QClipboard>
#include <QDir>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QMimeData>
#include <QPointer>
#include <QThreadPool>
#include <QThread>
#include <QtConcurrent/QtConcurrentRun>
#include <exception>
#include <utility>

namespace iiSocietyContainer {
namespace {
// Each direct notification can synchronously change the selection, destroy
// the menu or throw. Only the owner-thread lifetime guard survives delivery.
template<class Notify>
bool observeAction(FileActions *owner, Notify &&notify) noexcept {
    const QPointer<FileActions> live(owner);
    try { notify(); }
    catch (...) { /* The operation's result was published before notification. */ }
    return !live.isNull();
}

// Snapshot all three values before changed() can initiate another request.
// A receiver failure cannot suppress the next distinct result notification.
void announceResult(FileActions *owner, QString source, QString path, QString error) {
    if (!observeAction(owner, [&] { emit owner->changed(); })) return;
    if (!observeAction(owner, [&] { emit owner->operationFinished(source, path, error); })) return;
    if (error.isEmpty()) {
        observeAction(owner, [&] { emit owner->completed(path); });
        return;
    }
    if (!path.isEmpty() && !observeAction(owner, [&] { emit owner->partiallyCompleted(path, error); })) return;
    observeAction(owner, [&] { emit owner->failed(error); });
}

// A native iiGUI window may coexist with only QCoreApplication. Qt owns
// its clipboard on the GUI thread, and may return null even on that thread.
QClipboard *availableClipboard() {
    const auto *app = qobject_cast<QGuiApplication *>(QCoreApplication::instance());
    return app && app->thread() == QThread::currentThread() ? QGuiApplication::clipboard() : nullptr;
}
// Read one snapshot. A previous canPaste() answer does not establish that
// a new clipboard owner still supplies the same MIME data or URLs.
QStringList clipboardPaths() {
    auto *clipboard = availableClipboard();
    const auto *mime = clipboard ? clipboard->mimeData() : nullptr;
    if (!mime) return {};
    const auto urls = mime->urls();
    if (urls.isEmpty() || urls.size() > 128) return {};
    QStringList paths;
    for (const auto &url : urls) {
        if (!url.isLocalFile() || url.toLocalFile().isEmpty()) return {};
        paths.append(url.toLocalFile());
    }
    return paths;
}
bool publishClipboardFiles(const QStringList &paths) {
    auto *clipboard = availableClipboard();
    if (!clipboard) return false;
    QList<QUrl> urls;
    for (const auto &path : paths) urls.append(QUrl::fromLocalFile(path));
    auto *mime = new QMimeData;
    mime->setUrls(urls);
    clipboard->setMimeData(mime);
    return true;
}
QThreadPool *operationPool() {
    static QPointer<QThreadPool> pool;
    if (!pool) {
        pool = new QThreadPool(QCoreApplication::instance());
        pool->setMaxThreadCount(4);
        pool->setExpiryTimeout(30000);
    }
    return pool;
}
QThreadPool *inspectionPool() {
    static QPointer<QThreadPool> pool;
    if (!pool) {
        pool = new QThreadPool(QCoreApplication::instance());
        pool->setMaxThreadCount(2);
        pool->setExpiryTimeout(30000);
    }
    return pool;
}
struct PathCapabilities { bool editable = false; bool inDeleted = false; };
}

// One request owns its own materialization state. It is attached to the
// application rather than a view so destroying a menu cannot cancel a file
// operation or wait for the worker on the GUI thread.
class FileActions::Request final : public QObject {
public:
    Request(FileActions *owner, quint64 id, Operation operation, QString source,
            QString argument, QStringList sources)
        : QObject(QCoreApplication::instance()), m_owner(owner), m_id(id), m_operation(operation),
          m_source(std::move(source)), m_argument(std::move(argument)), m_sources(std::move(sources)) {}
    void start() try {
        if (m_operation == Paste || m_operation == Rename || m_operation == Trash || m_operation == Remove
            || m_operation == Restore || m_operation == RestoreTo) { execute(); return; }
        auto *download = new StorageDirectoryModel(this);
        connect(download, &StorageDirectoryModel::activated, this, [this] { execute(); });
        connect(download, &StorageDirectoryModel::downloadFailed, this, [this](const QString &error) { finish({}, error); });
        download->openPath(m_source, true);
    } catch (...) {
        finish({}, tr("The selected item could not be prepared."));
    }
private:
    // Once dispatched, never submit a replacement operation automatically.
    // A failed handoff may already have changed the underlying file.
    void execute() try {
        if (m_started || m_done) return;
        m_started = true;
        if (m_operation == Clipboard || m_operation == Share) {
            QString error;
            if (m_operation == Clipboard) {
                if (!publishClipboardFiles({m_source})) error = tr("The clipboard is unavailable.");
            }
            else FileActions::shareFiles({m_source}, &error);
            finish(m_source, error); return;
        }
        const auto source = m_source, argument = m_argument;
        const auto sources = m_operation == Paste ? m_sources : QStringList{m_source};
        const auto operation = m_operation;
        auto *watcher = new QFutureWatcher<FileOperations::Result>(this);
        connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
            const auto result = detail::publishedResult(watcher->future()).value_or(
                FileOperations::Result{{}, tr("The file operation was interrupted. Check the file before retrying.")});
            finish(result.path, result.error);
        });
        watcher->setFuture(QtConcurrent::run(operationPool(), [source, argument, operation, sources] {
            try {
            const auto drive = FileOperations::containingDrive(operation == Paste ? argument : source);
            if (!drive) return FileOperations::Result{{}, FileActions::tr("The Society container is unavailable.")};
            const auto action = operation == Duplicate ? FileOperations::Action::Duplicate
                : operation == Rename ? FileOperations::Action::Rename : operation == Trash ? FileOperations::Action::Trash
                : operation == Remove ? FileOperations::Action::Remove : operation == Restore ? FileOperations::Action::Restore
                : operation == RestoreTo ? FileOperations::Action::RestoreTo : FileOperations::Action::Copy;
            FileOperations::Result result;
            for (const auto &path : sources) {
                result = FileOperations(*drive).perform(action, path, argument);
                if (!result) break;
            }
            return result;
            } catch (const std::exception &error) {
                return FileOperations::Result{{}, QString::fromUtf8(error.what())};
            } catch (...) {
                return FileOperations::Result{{}, FileActions::tr("The file operation was interrupted. Check the file before retrying.")};
            }
        }));
    } catch (...) {
        finish({}, tr("The file operation was interrupted. Check the file before retrying."));
    }
    void finish(const QString &path, const QString &error) {
        if (m_done) return;
        m_done = true;
        deleteLater();
        if (m_owner) m_owner->finish(m_id, m_operation, m_source, path, error);
    }
    QPointer<FileActions> m_owner;
    quint64 m_id;
    Operation m_operation;
    QString m_source, m_argument;
    QStringList m_sources;
    bool m_done = false, m_started = false;
};

FileActions::FileActions(QObject *parent) : QObject(parent) {
    if (auto *clipboard = availableClipboard())
        connect(clipboard, &QClipboard::dataChanged, this, [this] {
            observeAction(this, [&] { emit clipboardChanged(); });
        });
}
FileActions::~FileActions() = default;
void FileActions::setPath(const QString &path) {
    if (m_path == path) return;
    m_path = path;
    const auto epoch = ++m_pathEpoch;
    m_editable = false;
    m_inDeleted = false;
    if (!observeAction(this, [&] { emit pathChanged(); }) || epoch != m_pathEpoch) return;
    if (!observeAction(this, [&] { emit eligibilityChanged(); }) || epoch != m_pathEpoch) return;
    if (m_path.isEmpty()) return;
    auto *watcher = new QFutureWatcher<PathCapabilities>(this);
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, epoch] {
        const auto capabilities = detail::publishedResult(watcher->future()).value_or(PathCapabilities{});
        watcher->deleteLater();
        if (epoch != m_pathEpoch) return;
        m_editable = capabilities.editable;
        m_inDeleted = capabilities.inDeleted;
        observeAction(this, [&] { emit eligibilityChanged(); });
    });
    try {
        watcher->setFuture(QtConcurrent::run(inspectionPool(), [path = m_path] {
            try {
                const auto drive = FileOperations::containingDrive(path);
                if (!drive) return PathCapabilities{};
                return PathCapabilities{FileOperations(*drive).editable(path),
                    path.startsWith(drive->sectionPath(StoreSection::Deleted) + '/')};
            } catch (...) { return PathCapabilities{}; }
        }));
    } catch (...) {
        // The selection remains ineligible until a successful inspection.
        watcher->deleteLater();
    }
}
bool FileActions::busyForPath(const QString &path) const {
    if (path.isEmpty()) return false;
    auto clean = QDir::cleanPath(path);
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
    clean = clean.normalized(QString::NormalizationForm_D).toCaseFolded();
#endif
    for (const auto &pending : m_operations) {
        auto other = QDir::cleanPath(pending);
#if defined(Q_OS_MACOS) || defined(Q_OS_WIN)
        other = other.normalized(QString::NormalizationForm_D).toCaseFolded();
#endif
        if (clean == other || clean.startsWith(other + '/') || other.startsWith(clean + '/')) return true;
    }
    return false;
}
bool FileActions::editable() const { return m_editable; }
bool FileActions::inDeleted() const { return m_inDeleted; }
bool FileActions::canPaste() const {
    return !clipboardPaths().isEmpty();
}
void FileActions::copyFiles(const QStringList &paths) {
    (void)publishClipboardFiles(paths);
}
void FileActions::copyPath() {
    if (m_path.isEmpty()) return;
    if (auto *clipboard = availableClipboard()) {
        const QPointer<FileActions> owner(this);
        const auto path = m_path;
        clipboard->setText(path);
        if (!owner) return;
        m_status = tr("Path copied.");
        m_error.clear();
    } else {
        m_status = m_error = tr("The clipboard is unavailable.");
    }
    observeAction(this, [&] { emit changed(); });
}
void FileActions::copy() { begin(Clipboard, m_path); }
void FileActions::duplicate() { begin(Duplicate, m_path); }
void FileActions::rename(const QString &name) { begin(Rename, m_path, name); }
void FileActions::trash() { begin(Trash, m_path); }
void FileActions::remove() { begin(Remove, m_path); }
void FileActions::removePath(const QString &path) { begin(Remove, path); }
void FileActions::restore() { begin(Restore, m_path); }
void FileActions::restoreTo(const QUrl &folder) {
    const auto local = folder.isLocalFile() ? folder.toLocalFile() : QString();
    begin(RestoreTo, m_path, local.isEmpty() ? QString() : QDir::cleanPath(local));
}
void FileActions::share() { begin(Share, m_path); }
void FileActions::paste(const QString &folder) {
    const auto sources = clipboardPaths();
    if (sources.isEmpty()) return;
    begin(Paste, sources.first(), folder, sources);
}
void FileActions::begin(Operation operation, const QString &source, const QString &argument, const QStringList &sources) {
    if (source.isEmpty() || busyForPath(source) || m_operations.size() >= 128) {
        m_error = source.isEmpty() ? tr("Select a file first.") : busyForPath(source)
            ? tr("An operation on this item is already in progress.") : tr("Too many file operations are pending.");
        m_status = m_error;
        announceResult(this, source, {}, m_error);
        return;
    }
    const auto id = ++m_nextOperation;
    // source may alias m_path. Own the complete request before notifying
    // the menu so a new selection can never redirect an accepted deletion.
    const QPointer<Request> request = new Request(this, id, operation, source, argument, sources);
    m_operations.insert(id, source);
    m_error.clear();
    m_status = operation == Trash ? tr("Moving to Deleted…") : operation == Remove ? tr("Removing from Deleted…")
        : operation == Restore || operation == RestoreTo ? tr("Putting back…")
        : operation == Duplicate || operation == Paste ? tr("Copying…") : tr("Preparing the selected item…");
    observeAction(this, [&] { emit changed(); });
    if (request) request->start();
}
void FileActions::finish(quint64 id, Operation operation, const QString &source, const QString &path, const QString &error) {
    if (!m_operations.remove(id)) return;
    m_error = error;
    m_status = !error.isEmpty() ? error : busy() ? tr("%1 file operation(s) in progress.").arg(activeCount())
        : operation == Clipboard ? tr("File copied. Use Paste in the destination folder.")
        : operation == Trash ? tr("Moved to Deleted. Put it back to restore its original location.")
        : operation == Restore ? tr("Returned to its original location.") : operation == RestoreTo ? tr("Returned to the selected folder.")
        : operation == Share ? tr("Choose a sharing destination.") : tr("Done.");
    announceResult(this, source, path, error);
}
#ifndef Q_OS_MACOS
bool FileActions::sharingAvailable() { return false; }
bool FileActions::shareFiles(const QStringList &, QString *error) {
    if (error) *error = tr("Native sharing is unavailable on this platform."); return false;
}
#endif
}
