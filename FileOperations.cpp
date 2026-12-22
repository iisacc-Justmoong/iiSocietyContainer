#include <iiFileProviderStorage.h>
#include <iiFileProviderDevice.h>
#include <iiFileProviderPresentation.h>
#include <iiFileProviderNative.h>
#include <ObjectSource.h>
#include <FileCatalog.h>
#include <DirectoryMetadataIndex.h>
#include "FileOperations.h"
#include "StorageMap.h"
#include "SharedStorage.h"
#include "ModelStore.h"
#include "DiskImage.h"
#include "src/AssetCompanions.h"
#include "src/AssetTransfer.h"
#include "src/DeletedOrigins.h"
#include "src/ExclusiveRename.h"
#include "src/FileTreePaths.h"
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QUuid>
#include <cerrno>
#include <chrono>
#include <mutex>
#include <set>
#include <string_view>
#include <vector>
#if defined(Q_OS_WIN)
#include <qt_windows.h>
#else
#include <sys/stat.h>
#endif
#ifdef Q_OS_MACOS
#include <copyfile.h>
#endif

namespace iiSocietyContainer {
namespace {
/// Capture and verify indexed metadata before changing a native asset. The
/// index keeps only document addresses, so the document bytes remain with the
/// file and can be moved without copying the file into an object store.
class DirectoryMetadataOperation final {
public:
    DirectoryMetadataOperation(const QString &container, const QString &source)
        : m_root(detail::nativePath(container)), m_source(detail::nativePath(source)) {
    namespace fs=std::filesystem;
    const auto relative=m_source.lexically_relative(m_root);
    if (relative.empty() || relative.is_absolute() || *relative.begin()=="..") return;
    const auto bytes=relative.generic_u8string();
    m_prefix={reinterpret_cast<const char *>(bytes.data()),bytes.size()};
    const auto database=m_root/".iisacc-file-provider"/"metadata-paths.sqlite3";
    std::error_code error;
    const auto state=fs::symlink_status(database,error);
    if (error && error!=std::errc::no_such_file_or_directory) throw std::runtime_error(error.message());
    if (!fs::exists(state) && !fs::is_symlink(state)) return;
    m_index=std::make_unique<iiFileProvider::DirectoryMetadataIndex>(m_root,
        iiFileProvider::DirectoryMetadataIndex::Access::ReadWrite);
    if (m_index->contains(m_prefix)) add(m_prefix);
    if (!QFileInfo(source).isDir()) return;
    const auto prefix=m_prefix+'/';
    auto cursor=m_prefix+".iisacc.json";
    for (;;) {
        const auto page=m_index->pathsPage(cursor,128);
        for (const auto &address:page.paths) {
            if (address.starts_with(prefix)) {
                constexpr std::string_view suffix=".iisacc.json";
                if (!address.ends_with(suffix)) throw std::runtime_error("The metadata index contains an invalid address.");
                add(address.substr(0,address.size()-suffix.size()));
            } else if (address>=prefix) return;
        }
        if (!page.next) return;
        cursor=*page.next;
    }
    }
    /// True when the selected item or a descendant has indexed metadata.
    [[nodiscard]] bool empty() const noexcept { return m_items.empty(); }
    /// Move each verified document after the corresponding native move.
    void relocate(const QString &destination) {
        if (empty()) return;
        const auto relative=detail::nativePath(destination).lexically_relative(m_root).generic_u8string();
        const std::string prefix(reinterpret_cast<const char *>(relative.data()),relative.size());
        for (const auto &item:m_items)
            (void)m_index->relocateAsset(item.first,prefix+item.first.substr(m_prefix.size()),item.second);
    }
    /// Give explicitly copied files new metadata identities while preserving
    /// descriptive fields. A copied directory may already contain the exact
    /// old sidecar; do not adopt any unexpected destination document.
    void copyTo(const QString &destination) {
        if (empty()) return;
        const auto relative=detail::nativePath(destination).lexically_relative(m_root).generic_u8string();
        const std::string prefix(reinterpret_cast<const char *>(relative.data()),relative.size());
        for (const auto &item:m_items) {
            const auto name=prefix+item.first.substr(m_prefix.size());
            auto sidecar=m_root/std::filesystem::path(std::u8string(name.begin(),name.end()));
            sidecar += ".iisacc.json";
            const auto status=std::filesystem::symlink_status(sidecar);
            if (std::filesystem::exists(status) || std::filesystem::is_symlink(status)) {
                if (std::filesystem::is_symlink(status) || !std::filesystem::is_regular_file(status))
                    throw std::runtime_error("Copied metadata is redirected.");
                QFile file(QString::fromStdU16String(sidecar.u16string()));
                if (!file.open(QIODevice::ReadOnly) || file.readAll()!=QByteArray::fromStdString(item.second))
                    throw std::runtime_error("Copied metadata changed before publication.");
                file.close();
                if (!QFile::remove(file.fileName())) throw std::runtime_error("Cannot replace copied metadata safely.");
            }
            const auto initial=m_index->observeAsset(name);
            auto copy=QJsonDocument::fromJson(QByteArray::fromStdString(initial)).object();
            const auto original=QJsonDocument::fromJson(QByteArray::fromStdString(item.second)).object();
            copy.insert("metadata",original.value("metadata"));
            copy.insert("collections",original.value("collections"));
            copy.insert("revision",copy.value("revision").toInteger()+1);
            m_index->put(name,QJsonDocument(copy).toJson(QJsonDocument::Compact).toStdString(),initial);
        }
    }
    /// Remove matching metadata while the native asset still exists. Roll back
    /// earlier removals if another document cannot be removed safely.
    void erase() {
        std::size_t removed=0;
        try {
            for (const auto &item:m_items) {
                if (!m_index->prepareErasure(item.first,item.second)) throw std::runtime_error("The indexed metadata disappeared.");
                ++removed;
            }
        } catch (...) {
            while (removed) { --removed; m_index->put(m_items[removed].first,m_items[removed].second); }
            throw;
        }
        m_erased=true;
    }
    /// Restore metadata when deleting the asset itself failed.
    void restore() {
        if (!m_erased) return;
        for (const auto &item:m_items) m_index->put(item.first,item.second);
        m_erased=false;
    }
    /// Collect only prepared entries so all selected histories are finalized
    /// together after their native assets have actually been removed.
    void collectErasures(std::vector<iiFileProvider::DirectoryMetadataErasure> &entries) const {
        if(!m_erased)return;
        for(const auto &item:m_items)entries.push_back({item.first,item.second});
    }
private:
    /// Read one exact owner-bound document before any filesystem mutation.
    void add(const std::string &name) {
        const auto document=m_index->read(name);
        if (!document) throw std::runtime_error("The indexed metadata is unavailable.");
        m_items.emplace_back(name,*document);
    }
    std::filesystem::path m_root,m_source;
    std::string m_prefix;
    std::unique_ptr<iiFileProvider::DirectoryMetadataIndex> m_index;
    std::vector<std::pair<std::string,std::string>> m_items;
    bool m_erased=false;
};
/// Read a stable local file identity without opening its contents.
QString nativeIdentity(const QString &path) {
#if defined(Q_OS_WIN)
    const auto handle=CreateFileW(reinterpret_cast<LPCWSTR>(path.utf16()),FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    if (handle==INVALID_HANDLE_VALUE) return {};
    BY_HANDLE_FILE_INFORMATION info{};
    const bool ok=GetFileInformationByHandle(handle,&info); CloseHandle(handle);
    if (!ok || (info.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY))) return {};
    return QStringLiteral("%1:%2:%3").arg(info.dwVolumeSerialNumber).arg(info.nFileIndexHigh).arg(info.nFileIndexLow);
#else
    struct stat info{};
    if (::lstat(QFile::encodeName(path).constData(),&info)!=0 || !S_ISREG(info.st_mode)) return {};
    return QStringLiteral("%1:%2").arg(qulonglong(info.st_dev)).arg(qulonglong(info.st_ino));
#endif
}
/// Verify a legacy catalog's file and private document before a cross-section
/// move, then attach the same classification to the verified destination.
class LegacyClassificationTransfer final {
public:
    LegacyClassificationTransfer(const SocietyDrive &drive,const QString &source,bool collectCatalogs=false)
        :m_drive(drive) {
        if (!QFileInfo(source).isFile()) return;
        const auto section=drive.sectionForPath(source);
        if (!section) return;
        const auto root=detail::nativePath(drive.rootPath());
        const auto sectionRoot=detail::nativePath(drive.sectionPath(*section));
        const auto relative=detail::nativePath(source).lexically_relative(sectionRoot);
        auto document=FileRepository::classificationDirectory(root,storeSectionKey(*section).toStdString())/relative;
        document += ".iisacc.json";
        std::error_code error;const auto status=std::filesystem::symlink_status(document,error);
        if (error && error!=std::errc::no_such_file_or_directory) throw std::runtime_error(error.message());
        auto actualStatus=status;
        if (!std::filesystem::exists(status) && !std::filesystem::is_symlink(status)) {
            document=detail::nativePath(source);document += ".iisacc.json";
            error.clear();actualStatus=std::filesystem::symlink_status(document,error);
            if (error && error!=std::errc::no_such_file_or_directory) throw std::runtime_error(error.message());
            if (!std::filesystem::exists(actualStatus) && !std::filesystem::is_symlink(actualStatus)) return;
        }
        if (std::filesystem::is_symlink(actualStatus) || !std::filesystem::is_regular_file(actualStatus))
            throw std::runtime_error("The private classification is redirected.");
        iiFileProvider::FileCatalog catalog(sectionRoot,iiFileProvider::FileCatalog::Access::ReadOnly,
            FileRepository::classificationDirectory(root,storeSectionKey(*section).toStdString()));
        const auto raw=relative.generic_u8string();
        const std::string name(reinterpret_cast<const char *>(raw.data()),raw.size());
        const auto item=catalog.lookupPath(name);
        if (!item || !catalog.matchesIdentity(item->key,name))
            throw std::runtime_error("The private classification owner cannot be verified.");
        const auto supplied=iiFileProvider::FileCatalog::classificationDocumentAt(detail::nativePath(source),document);
        const auto actual=QJsonDocument::fromJson(QByteArray::fromStdString(supplied)).object();
        const auto expected=QJsonDocument::fromJson(QByteArray::fromStdString(catalog.metadataDocument(item->key))).object();
        if (actual.value("fileKey")!=expected.value("fileKey") || actual.value("revision")!=expected.value("revision") ||
            actual.value("metadata")!=expected.value("metadata") || actual.value("collections")!=expected.value("collections"))
            throw std::runtime_error("The private classification differs from its verified catalog owner.");
        m_identity=nativeIdentity(source);
        if (m_identity.isEmpty()) throw std::runtime_error("The classified file identity is unavailable.");
        m_section=*section; m_key=item->key; m_document=supplied;
        // A prior move can leave the same classification indexed in several
        // section catalogs. Capture each exact revision before final deletion.
        if (collectCatalogs) for (const auto candidate:drive.sections()) {
            const auto candidateRoot=detail::nativePath(drive.sectionPath(candidate));
            if (!std::filesystem::exists(candidateRoot/".iisacc-file-provider/catalog.sqlite3")) continue;
            iiFileProvider::FileCatalog indexed(candidateRoot,iiFileProvider::FileCatalog::Access::ReadOnly,
                FileRepository::classificationDirectory(root,storeSectionKey(candidate).toStdString()));
            const auto found=indexed.lookup(m_key); if (!found) continue;
            const auto snapshot=QJsonDocument::fromJson(QByteArray::fromStdString(indexed.metadataDocument(m_key))).object();
            if (snapshot.value("metadata")!=expected.value("metadata") || snapshot.value("collections")!=expected.value("collections"))
                throw std::runtime_error("A catalog contains a conflicting classification owner.");
            m_catalogs.push_back({candidate,found->revision});
        }
    }
    /// Cross-volume copies have a new native identity and require an explicit
    /// verified rebinding; ordinary same-volume moves preserve this identity.
    [[nodiscard]] bool hasOwner() const noexcept { return !m_key.empty(); }
    /// Remove any still-present captured catalog entries after the native item
    /// and its selected history have been removed. Conflicts fail closed.
    void forgetCatalogs() const {
        for (const auto &[section,revision]:m_catalogs) {
            const auto root=detail::nativePath(m_drive.rootPath());
            const auto sectionRoot=detail::nativePath(m_drive.sectionPath(section));
            iiFileProvider::FileCatalog catalog(sectionRoot,iiFileProvider::FileCatalog::Access::ReadWrite,
                FileRepository::classificationDirectory(root,storeSectionKey(section).toStdString()));
            const auto current=catalog.lookup(m_key);
            if (!current) continue;
            if (current->revision!=revision) throw std::runtime_error("A catalog changed before final deletion.");
            catalog.forget(m_key,revision);
        }
    }
    /// Rebind only the same native file and exact verified document.
    void complete(const QString &destination) const {
        if (m_key.empty()) return;
        const auto section=m_drive.sectionForPath(destination);
        if (!section) throw std::runtime_error("The classified file left its container.");
        if (nativeIdentity(destination)!=m_identity) throw std::runtime_error("The moved classified file changed identity.");
        const auto root=detail::nativePath(m_drive.rootPath());
        const auto sectionRoot=detail::nativePath(m_drive.sectionPath(*section));
        const auto relative=detail::nativePath(destination).lexically_relative(sectionRoot);
        auto document=FileRepository::classificationDirectory(root,storeSectionKey(*section).toStdString())/relative;
        document += ".iisacc.json";
        if (iiFileProvider::FileCatalog::classificationDocumentAt(detail::nativePath(destination),document)!=m_document)
            throw std::runtime_error("The moved classification changed during transfer.");
        iiFileProvider::FileCatalog catalog(sectionRoot,iiFileProvider::FileCatalog::Access::Create,
            FileRepository::classificationDirectory(root,storeSectionKey(*section).toStdString()));
        const auto raw=relative.generic_u8string();
        const std::string name(reinterpret_cast<const char *>(raw.data()),raw.size());
        const auto result=catalog.registerFile(name);
        if (!result.metadataWritten || result.file.key!=m_key)
            throw std::runtime_error("The moved classification could not retain its owner.");
    }
private:
    SocietyDrive m_drive;
    StoreSection m_section{};
    QString m_identity;
    std::string m_key,m_document;
    std::vector<std::pair<StoreSection,std::uint64_t>> m_catalogs;
};
/// Publish copied portable classifications as new directory-owned documents.
/// The group planner selected the exact source sidecars; verify their copied
/// bytes and preserve descriptive fields without reusing their resource IDs.
void publishCopiedClassificationsImpl(const SocietyDrive &drive,const QList<QPair<QString,QString>> &group) {
    const auto root=detail::nativePath(drive.rootPath());
    for (const auto &asset:group) {
        if (iiFileProvider::native::Presentation::isControlFile(detail::nativePath(asset.first).filename())) continue;
        if (!QFileInfo(asset.second).isFile()) continue;
        const auto section=drive.sectionForPath(asset.second); if (!section) continue;
        const auto sectionRoot=detail::nativePath(drive.sectionPath(*section));
        const auto nativeAsset=detail::nativePath(asset.second);
        auto target=FileRepository::classificationDirectory(root,storeSectionKey(*section).toStdString())/
                    nativeAsset.lexically_relative(sectionRoot);
        target += ".iisacc.json";
        const auto targetString=QString::fromStdU16String(target.u16string());
        const auto member=std::find_if(group.begin(),group.end(),[&](const auto &item){return item.second==targetString;});
        if (member==group.end()) continue;
        if (drive.sectionForPath(asset.first)) {
            LegacyClassificationTransfer verified(drive,asset.first);
            if (!verified.hasOwner()) throw std::runtime_error("The copied classification has no verified source owner.");
        }
        const auto sourceDocument=detail::nativePath(member->first);
        const auto sourceBytes=iiFileProvider::native::File::read(sourceDocument,iiFileProvider::FileCatalog::maximumMetadataBytes);
        (void)iiFileProvider::FileCatalog::classificationDocumentAt(detail::nativePath(asset.first),sourceDocument);
        const auto original=QJsonDocument::fromJson(QByteArray::fromStdString(sourceBytes)).object();
        const auto raw=nativeAsset.lexically_relative(root).generic_u8string();
        const std::string name(reinterpret_cast<const char *>(raw.data()),raw.size());
        std::error_code statusError;const auto status=std::filesystem::symlink_status(target,statusError);
        if (statusError && statusError!=std::errc::no_such_file_or_directory) throw std::runtime_error(statusError.message());
        if (!std::filesystem::exists(status) && !std::filesystem::is_symlink(status)) {
            const auto database=root/".iisacc-file-provider/metadata-paths.sqlite3";
            if (!std::filesystem::exists(database)) throw std::runtime_error("A copied classification is missing.");
            iiFileProvider::DirectoryMetadataIndex existing(root,iiFileProvider::DirectoryMetadataIndex::Access::ReadOnly);
            const auto prior=existing.read(name);
            if (!prior) throw std::runtime_error("A copied classification is missing.");
            const auto parsed=QJsonDocument::fromJson(QByteArray::fromStdString(*prior)).object();
            if (parsed.value("metadata")!=original.value("metadata") || parsed.value("collections")!=original.value("collections"))
                throw std::runtime_error("Previously copied metadata no longer matches its source.");
            (void)existing.inspectAsset(name);
            continue;
        }
        if (std::filesystem::is_symlink(status) || !std::filesystem::is_regular_file(status))
            throw std::runtime_error("The copied classification is redirected.");
        if (iiFileProvider::native::File::read(target,iiFileProvider::FileCatalog::maximumMetadataBytes)!=sourceBytes)
            throw std::runtime_error("The copied classification changed before publication.");
        iiFileProvider::DirectoryMetadataIndex index(root,iiFileProvider::DirectoryMetadataIndex::Access::Create);
        std::string published=index.observeAsset(name);
        try {
            auto document=QJsonDocument::fromJson(QByteArray::fromStdString(published)).object();
            document.insert("metadata",original.value("metadata"));
            document.insert("collections",original.value("collections"));
            document.insert("revision",document.value("revision").toInteger()+1);
            const auto updated=QJsonDocument(document).toJson(QJsonDocument::Compact).toStdString();
            index.put(name,updated,published);published=updated;
            if (iiFileProvider::native::File::read(target,iiFileProvider::FileCatalog::maximumMetadataBytes)!=sourceBytes ||
                !iiFileProvider::native::File::remove(target))
                throw std::runtime_error("The copied classification changed before cleanup.");
        } catch (...) {
            try { (void)index.erase(name,published); }
            catch (...) { throw std::runtime_error("Copied metadata requires reconciliation at the destination."); }
            throw;
        }
    }
}
std::mutex relocationMutex;
FileOperations::RelocationHandler relocationHandler;
class RelocationNotice final {
public:
    RelocationNotice(QString container, QString source, QString destination)
        : m_container(std::move(container)), m_source(std::move(source)), m_destination(std::move(destination)) {
        { std::lock_guard lock(relocationMutex); m_handler = relocationHandler; }
        if (m_handler) m_handler(m_container, m_source, m_destination, FileOperations::RelocationPhase::Prepare);
    }
    ~RelocationNotice() {
        if (m_handler && m_pending) {
            try { m_handler(m_container, m_source, m_destination, FileOperations::RelocationPhase::Cancel); }
            catch (...) {}
        }
    }
    void commit() {
        m_pending = false; // A failed commit must retain the prepared recovery record.
        if (m_handler) m_handler(m_container, m_source, m_destination, FileOperations::RelocationPhase::Commit);
    }
    void retain() { m_pending = false; }
private:
    QString m_container, m_source, m_destination;
    FileOperations::RelocationHandler m_handler;
    bool m_pending = true;
};
bool modelPath(const SocietyDrive &drive, const QString &path) {
    return drive.relativePath(path).section('/', 0, 0) == storeSectionName(StoreSection::Models);
}
bool confined(const SocietyDrive &drive, const QString &path, bool section = false) {
    if (!drive.isValid() || !QFileInfo(path).isAbsolute() || path != iiFileProvider::Directory::cleanPath(path)) return false;
    const auto relative = drive.relativePath(path);
    if (relative.isEmpty()) return false;
    bool known = false;
    for (const auto s : allStoreSections()) known |= relative.section('/', 0, 0) == storeSectionName(s);
    if (!known || (!section && !relative.contains('/'))) return false;
    auto current = drive.resolvePath(relative.section('/', 0, 0));
    if (current.isEmpty() || !QFileInfo(current).isDir() || QFileInfo(current).isSymLink()
        || QFileInfo(current).canonicalFilePath() != current) return false;
    bool first = true;
    for (const auto &part : relative.split('/')) {
        if (part.isEmpty() || part == "." || part == ".." || part.contains('\\') || part.contains(':')
            || part.contains(QChar::Null) || part.startsWith(".society-") || part.startsWith(".iiwebserver-")
            || iiFileProvider::native::Presentation::isControlFile(detail::nativePath(part))) return false;
        if (first) { first = false; continue; }
        current += '/' + part; const QFileInfo info(current);
        if (info.isSymLink() || info.isJunction() || (info.exists() && info.canonicalFilePath() != current)) return false;
    }
    return true;
}
bool caseOnlyAlias(const QFileInfo &source, const QString &name) {
    if (name == source.fileName() || name.compare(source.fileName(), Qt::CaseInsensitive) != 0
        || name.contains('/') || name.contains('\\') || name.contains(':') || name.contains(QChar::Null)) return false;
    const auto parent = source.absoluteDir();
    const auto target = parent.filePath(name);
    const QFileInfo other(target);
    if (!other.exists() || other.isSymLink() || other.isJunction()) return false;
    // Distinct hard links are distinct directory entries, even when they have
    // the same inode. Only use a temporary name for a spelling of this entry.
    const auto entries = parent.entryList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    if (entries.contains(name, Qt::CaseSensitive)) return false;
    std::error_code error;
    return std::filesystem::equivalent(detail::nativePath(source.absoluteFilePath()), detail::nativePath(target), error) && !error;
}
bool copyTree(const QString &source, const QString &destination, QString *error) {
    const QFileInfo before(source);
    if (before.isSymLink() || before.isJunction() || (!before.isFile() && !before.isDir())) {
        *error = "This item contains an unavailable file or a symbolic link."; return false;
    }
    if (before.isDir()) {
        if (!iiFileProvider::Directory().mkdir(destination)) { *error = "Could not create the copy."; return false; }
        const iiFileProvider::Directory directory(source);
        const auto entries = directory.entryList(iiFileProvider::Directory::AllEntries | iiFileProvider::Directory::Hidden | iiFileProvider::Directory::System | iiFileProvider::Directory::NoDotAndDotDot, iiFileProvider::Directory::Name);
        if (!before.isReadable()) { *error = "The source folder cannot be read."; return false; }
        for (const auto &name : entries) {
            if (name == ".iisacc-temporary.lock") continue;
            if (!copyTree(directory.filePath(name), iiFileProvider::Directory(destination).filePath(name), error)) return false;
        }
        if (entries != directory.entryList(iiFileProvider::Directory::AllEntries | iiFileProvider::Directory::Hidden | iiFileProvider::Directory::System | iiFileProvider::Directory::NoDotAndDotDot, iiFileProvider::Directory::Name)) {
            *error = "The folder changed while it was being copied. Try again."; return false;
        }
    } else {
        bool copied = false;
#ifdef Q_OS_MACOS
        // APFS clones avoid rereading multi-GB model weights. Other filesystems
        // transparently fall back to copyfile's ordinary data copy.
        copied = ::copyfile(iiFileProvider::FileDevice::encodeName(source).constData(), iiFileProvider::FileDevice::encodeName(destination).constData(),
                            nullptr, COPYFILE_ALL | COPYFILE_CLONE | COPYFILE_EXCL | COPYFILE_NOFOLLOW_SRC) == 0;
#else
        copied = iiFileProvider::FileDevice::copy(source, destination);
#endif
        if (!copied) { *error = "Could not copy this file. Check available space and access."; return false; }
    }
    const QFileInfo after(source);
    if (!after.exists() || after.isSymLink() || after.isDir() != before.isDir() || after.size() != before.size()
        || after.lastModified() != before.lastModified() || after.metadataChangeTime() != before.metadataChangeTime()) {
        *error = "The source changed while it was being copied. Try again."; return false;
    }
    return true;
}
bool removeTree(const QString &path) {
#ifdef Q_OS_WIN
    const QFileInfo info(path);
    if (info.isDir()) {
        if (info.isSymLink() || info.isJunction())
            return RemoveDirectoryW(reinterpret_cast<LPCWSTR>(path.utf16())) != FALSE;
        const auto children = iiFileProvider::Directory(path).entryInfoList(iiFileProvider::Directory::AllEntries | iiFileProvider::Directory::Hidden | iiFileProvider::Directory::System | iiFileProvider::Directory::NoDotAndDotDot);
        for (const auto &child : children)
            if (!removeTree(child.absoluteFilePath())) return false;
        return iiFileProvider::Directory().rmdir(path);
    }
    return iiFileProvider::FileDevice::remove(path);
#else
    return QFileInfo(path).isDir() && !QFileInfo(path).isSymLink() ? iiFileProvider::Directory(path).removeRecursively() : iiFileProvider::FileDevice::remove(path);
#endif
}
bool moveWithoutCopy(const QString &source, const QString &destination) {
    return detail::renameWithoutCopy(source, destination);
}
bool assetMoves(const QString &source, const QString &destination, bool model,
                QList<QPair<QString, QString>> *moves, QString *error, bool stabilize = false,
                QStringList *reserved = nullptr) {
    const auto object = detail::AssetObject::plan(source, destination, model, stabilize, error);
    if (!object) return false;
    *moves = object->members;
    if (reserved) *reserved = object->reservedTargets;
    return true;
}
QString uniqueAssetPath(const QString &folder, const QString &name, const QString &source,
                        bool duplicate, bool model, QString *error,
                        const std::function<bool(const QString &)> &catalogReserved = {}) {
    const QFileInfo info(name); const auto suffix = info.suffix();
    const auto ext = suffix.isEmpty() ? QString() : '.' + suffix;
    const auto stem = ext.isEmpty() ? name : name.chopped(ext.size());
    for (int n = 1; n <= 10000; ++n) {
        const auto candidate = iiFileProvider::Directory(folder).filePath(
            stem + (duplicate ? (n == 1 ? QStringLiteral(" copy") : QStringLiteral(" copy %1").arg(n))
                              : (n == 1 ? QString() : QStringLiteral(" %1").arg(n))) + ext);
        QList<QPair<QString, QString>> moves; QStringList targets;
        if (!assetMoves(source, candidate, model, &moves, error, false, &targets)) return {};
        bool available = true;
        for (const auto &path : targets) {
            const QFileInfo target(path);
            if (target.exists() || target.isSymLink() || target.isJunction()) { available = false; break; }
        }
        if (available && catalogReserved) {
            try {
                for (const auto &move : moves) {
                    if (!iiFileProvider::native::Presentation::isControlFile(detail::nativePath(move.second).filename())
                        && catalogReserved(move.second)) { available = false; break; }
                }
            } catch (const std::exception &failure) {
                if (error) *error = QString::fromUtf8(failure.what());
                return {};
            }
        }
        if (available) return candidate;
    }
    if (error) *error = QStringLiteral("No unused name is available for the asset and its companions.");
    return {};
}
bool moveAssets(const QList<QPair<QString, QString>> &moves, QString *error, bool *restored, int *nativeError = nullptr) {
    if (restored) *restored = true;
    for (const auto &move : moves) {
        const QFileInfo target(move.second);
        if (target.exists() || target.isSymLink() || target.isJunction()) {
            if (error) *error = QStringLiteral("An asset or its metadata already exists at the destination.");
            if (nativeError) *nativeError = EEXIST;
            return false;
        }
    }
    QList<QPair<QString, QString>> completed;
    for (const auto &move : moves) {
        if (moveWithoutCopy(move.first, move.second)) { completed.append(move); continue; }
        const int code = errno;
        bool rolledBack = true;
        for (auto it = completed.crbegin(); it != completed.crend(); ++it)
            rolledBack = moveWithoutCopy(it->second, it->first) && rolledBack;
        if (restored) *restored = rolledBack;
        if (nativeError) *nativeError = code;
        if (error) *error = rolledBack
            ? QStringLiteral("Could not move the asset and all of its metadata. Existing files were not replaced.")
            : QStringLiteral("The asset move could not be fully rolled back. Check both locations before retrying.");
        return false;
    }
    return true;
}
bool acquireOperationLock(iiFileProvider::LockFile &lock, const std::stop_token *stop) {
    if (!stop) return lock.tryLock(2000);
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::minutes(2);
    while (!stop->stop_requested() && std::chrono::steady_clock::now()<deadline) {
        if (lock.tryLock(50)) return true;
        if (lock.error()!=QLockFile::LockFailedError) return false;
        const QFileInfo path(lock.fileName());
        if (path.isSymLink() || path.isJunction() || (path.exists() && !path.isFile())) return false;
    }
    return false;
}
QString operationLockError(const iiFileProvider::LockFile &lock, const std::stop_token *stop) {
    if (stop && stop->stop_requested()) return QStringLiteral("The operation was interrupted while waiting for the container.");
    if (stop) {
        const QFileInfo path(lock.fileName());
        if (lock.error()!=QLockFile::LockFailedError || path.isSymLink() || path.isJunction() || (path.exists() && !path.isFile()))
            return QStringLiteral("The container operation lock is unavailable or redirected.");
    }
    return QStringLiteral("Another Society operation is in progress. Try again.");
}
}
void detail::publishCopiedClassifications(const SocietyDrive &drive,const QList<QPair<QString,QString>> &group) {
    publishCopiedClassificationsImpl(drive,group);
}
void FileOperations::setRelocationHandler(RelocationHandler handler) {
    std::lock_guard lock(relocationMutex);
    relocationHandler = std::move(handler);
}
FileOperations::FileOperations(SocietyDrive drive) : m_drive(std::move(drive)) {}
std::optional<SocietyDrive> FileOperations::containingDrive(const QString &path) {
    if (!QFileInfo(path).isAbsolute()) return {};
    if (const auto root = DiskImage::containerRoot(path.toStdString())) return SocietyDrive::open(QString::fromStdString(root->string()));
    QString parent = iiFileProvider::Directory::cleanPath(path);
    for (;;) {
        if (QFileInfo::exists(iiFileProvider::Directory(parent).filePath(".society-drive.json"))) return SocietyDrive::open(parent);
        const auto ancestor = QFileInfo(parent).absolutePath();
        if (ancestor == parent) break; // Every Windows volume has its own root.
        parent = ancestor;
    }
    return {};
}
bool FileOperations::editable(const QString &path) const {
    return confined(m_drive, path);
}
FileOperations::Result FileOperations::createDirectory(const QString &parent, const QString &name) const {
    return createDirectoryImpl(parent, name, nullptr);
}
FileOperations::Result FileOperations::createDirectory(const QString &parent, const QString &name, std::stop_token stop) const {
    return createDirectoryImpl(parent, name, &stop);
}
FileOperations::Result FileOperations::createDirectoryImpl(const QString &parent, const QString &name, const std::stop_token *stop) const {
    auto failed = [](const QString &error) { return Result{{}, error}; };
    if (!m_drive.isReady() || !confined(m_drive, parent, true) || !QFileInfo(parent).isDir())
        return failed("Choose an available folder in this Society container.");
    if (name.isEmpty() || name.startsWith('.') || name.contains('/') || name.contains('\\')
        || name.contains(':') || name.contains(QChar::Null)) return failed("Enter a valid folder name.");
    const auto destination = iiFileProvider::Directory(parent).filePath(name);
    if (!editable(destination)) return failed("The destination is unavailable or protected.");
    const auto syncDirectory = m_drive.rootPath() + "/.society-sync";
    if (QFileInfo(syncDirectory).isSymLink() || !iiFileProvider::Directory().mkpath(syncDirectory))
        return failed("The Society operation directory is unavailable.");
    iiFileProvider::LockFile lock(syncDirectory + "/operation.lock"); lock.setStaleLockTime(0);
    if (!acquireOperationLock(lock, stop)) return failed(operationLockError(lock, stop));
    if (!m_drive.isReady() || !confined(m_drive, parent, true) || !QFileInfo(parent).isDir() || !editable(destination))
        return failed("The selected folder changed. Try again.");
    std::error_code error;
    if (!iiFileProvider::native::createDirectory(detail::nativePath(destination), error))
        return failed(error ? QString::fromStdString(error.message()) : QStringLiteral("An item with that name already exists."));
    return {destination, {}};
}
FileOperations::Result FileOperations::perform(Action action, const QString &source, const QString &argument) const {
    return performImpl(action, source, argument, nullptr);
}
FileOperations::Result FileOperations::perform(Action action, const QString &source, const QString &argument, std::stop_token stop) const {
    return performImpl(action, source, argument, &stop);
}
FileOperations::Result FileOperations::performImpl(Action action, const QString &source, const QString &argument, const std::stop_token *stop) const {
    auto failed = [](const QString &error) { return Result{{}, error}; };
    try {
    if ((action == Action::Move || action == Action::Restore || action == Action::RestoreTo) && !m_drive.isReady()) return failed("The Society drive is not ready.");
    const bool importing = action == Action::Copy;
    const QFileInfo sourceInfo(source);
    if (importing ? (!sourceInfo.isAbsolute() || sourceInfo.canonicalFilePath() != source || sourceInfo.isSymLink() || sourceInfo.isJunction()
                     || iiFileProvider::native::Presentation::isControlFile(detail::nativePath(sourceInfo.fileName()))) : !editable(source))
        return failed("This protected folder or redirected path cannot be changed.");
    const bool deleting = action == Action::Trash || action == Action::Remove;
    const bool restoring = action == Action::Restore || action == Action::RestoreTo;
    const bool direct = deleting || restoring;
    if (!QFileInfo::exists(source)) return failed(deleting
        ? "This item is not stored on this device. Delete it on the Society host."
        : restoring ? "This item is not stored on this device. Put it back on the Society host."
        : "Download this item from the Society host before changing it.");
    if (FileRepository::requiresLegacyMigration(detail::nativePath(m_drive.rootPath())))
        return failed("Legacy file history requires offline migration before changing files.");
    DirectoryMetadataOperation metadata(m_drive.rootPath(),source);
    using CompanionMetadata=std::pair<std::unique_ptr<DirectoryMetadataOperation>,QString>;
    std::vector<CompanionMetadata> companionMetadata;
    // A model group can contain independently indexed sibling assets. Capture
    // each owner before any member is moved, copied or permanently removed.
    const auto prepareCompanions=[&](const QList<QPair<QString,QString>> &group) {
        companionMetadata.clear();
        for (qsizetype i=1;i<group.size();++i) {
            const auto &item=group[i];
            if (iiFileProvider::native::Presentation::isControlFile(detail::nativePath(item.first).filename())) continue;
            if (sourceInfo.isDir() && item.first.startsWith(source+'/')) continue;
            auto owner=std::make_unique<DirectoryMetadataOperation>(m_drive.rootPath(),item.first);
            if (!owner->empty()) companionMetadata.emplace_back(std::move(owner),item.second);
        }
    };
    const auto hasDirectoryMetadata=[&] {return !metadata.empty() || !companionMetadata.empty();};
    QString storageError;
    const auto storage = SharedStorage::open(m_drive.rootPath(), &storageError);
    if (!storage) return failed(storageError);
    const auto sourceSection = m_drive.sectionForPath(source);
    std::unique_ptr<LegacyClassificationTransfer> legacyTransfer;
    if (metadata.empty() && (action==Action::Trash || action==Action::Remove || action==Action::Restore || action==Action::RestoreTo ||
                             action==Action::Rename || action==Action::Move))
        legacyTransfer=std::make_unique<LegacyClassificationTransfer>(m_drive,source,action==Action::Remove);
    // A project package owns its own revisions and must move as one directory;
    // its internal files are deliberately excluded from managed file capture.
    const bool projectPackage = sourceInfo.isDir()
        && sourceInfo.suffix().compare(QStringLiteral("iiproject"), Qt::CaseInsensitive) == 0;
    if (projectPackage && (action == Action::Duplicate || action == Action::Copy))
        return failed("Project package copying requires a project-aware copy operation.");
    if (projectPackage && action == Action::Rename
        && QFileInfo(argument).suffix().compare(QStringLiteral("iiproject"), Qt::CaseInsensitive) != 0)
        return failed("A project package must keep its .iiproject extension.");
    const bool directModelCopy = sourceInfo.isFile() &&
        ((action == Action::Duplicate && sourceSection == StoreSection::Models) ||
         (action == Action::Copy && m_drive.sectionForPath(argument) == StoreSection::Models));
    const bool modelRename = action == Action::Rename && sourceSection == StoreSection::Models
        && (sourceInfo.isFile() || (sourceInfo.isDir() && ModelClassifier::isPackage(source)));
    if (action == Action::Rename && !modelRename && caseOnlyAlias(sourceInfo, argument)) {
        const auto suffix = sourceInfo.suffix();
        const auto temporaryName = QStringLiteral("SocietyRename-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces))
            + (suffix.isEmpty() ? QString() : '.' + suffix);
        const auto first = performImpl(Action::Rename, source, temporaryName, stop);
        if (!first) return first;
        const auto second = performImpl(Action::Rename, first.path, argument, stop);
        if (second) return second;
        return {first.path, QStringLiteral("The item is temporarily named %1 because the case change could not finish: %2")
            .arg(first.path, second.error)};
    }
    if (modelRename && metadata.empty()) {
        if (!StorageMap(m_drive).isLocalAuthority())
            return failed("Rename this model on its Society host.");
        QString error;
        const auto store = ModelStore::open(m_drive.rootPath(), &error);
        if (!store) return failed(error);
        const auto models = m_drive.sectionPath(StoreSection::Models);
        auto repository = storage->fileRepository();
        QString destination;
        QString partialError;
        try {
            // Serialize only the rename and its metadata updates with the
            // indexer. Never snapshot or hash model weights for a path change.
            repository->withExclusiveOperation([&] {
                const auto moveAndTrack = [&](const QString &from, const QString &name) {
                    QList<QPair<QString, QString>> moved;
                    const auto intended = QFileInfo(from).absoluteDir().filePath(name);
                    std::unique_ptr<RelocationNotice> notice;
                    if (intended != from) notice = std::make_unique<RelocationNotice>(m_drive.rootPath(), from, intended);
                    const auto next = store->rename(from, name, &error, &moved);
                    if (next.isEmpty()) return false;
                    destination = next;
                    if (next == from) return true;
                    if (next != intended) { notice->retain(); throw std::runtime_error("Model destination changed during semantic preparation"); }
                    notice->commit();
                    for (const auto &asset : moved) {
                        const auto oldKey = storage->managedFilePath(StoreSection::Models,
                            iiFileProvider::Directory(models).relativeFilePath(asset.first));
                        const auto newKey = storage->managedFilePath(StoreSection::Models,
                            iiFileProvider::Directory(models).relativeFilePath(asset.second));
                        if (QFileInfo(asset.second).isDir() || repository->lookup(oldKey))
                            repository->relocated(oldKey, newKey, false);
                        if (QFileInfo(asset.second).isFile()) {
                            QString indexError;
                            if (store->indexAsset(asset.second, &indexError).isEmpty()) {
                                partialError = QStringLiteral("The model was renamed to %1, but its catalog needs synchronization: %2")
                                    .arg(destination, indexError);
                                return false;
                            }
                        }
                    }
                    return true;
                };
                if (!caseOnlyAlias(sourceInfo, argument)) { (void)moveAndTrack(source, argument); return; }
                const auto suffix = sourceInfo.suffix();
                const auto temporaryName = QStringLiteral("SocietyRename-%1").arg(QUuid::createUuid().toString(QUuid::WithoutBraces))
                    + (suffix.isEmpty() ? QString() : '.' + suffix);
                if (!moveAndTrack(source, temporaryName)) return;
                const auto temporary = destination;
                if (!moveAndTrack(temporary, argument)) {
                    const auto reason = error.isEmpty() ? QStringLiteral("The requested name is unavailable.") : error;
                    partialError = QStringLiteral("The model is temporarily named %1 because the case change could not finish: %2. Rename it again to continue.")
                        .arg(temporary, reason);
                }
            });
        } catch (const std::exception &e) {
            const auto reason = QString::fromUtf8(e.what());
            if (!destination.isEmpty() && destination != source)
                return {destination, QStringLiteral("The model was renamed to %1, but its managed index needs synchronization: %2")
                    .arg(destination, reason)};
            return failed(reason);
        }
        if (!partialError.isEmpty()) return {destination, partialError};
        return destination.isEmpty()
            ? failed(error.isEmpty() ? QStringLiteral("Could not rename this model. Try again.") : error)
            : Result{destination, {}};
    }
    std::unique_ptr<FileRepository> repository;
    const bool repositoryAvailable = !directModelCopy && std::filesystem::exists(
        FileRepository::packagePath(detail::nativePath(m_drive.rootPath())) / "objects.sqlite3");
    const auto openRepository = [&] {
        if (!repository && repositoryAvailable) {
            FileRepositoryContext context;
            context.description = deleting ? "Delete Society file" : importing ? "Import Society file" : "Move or copy Society file";
            repository = storage->fileRepository(std::move(context));
        }
    };
    if (!direct) openRepository();
    const auto logicalSource = !importing && sourceSection ? storage->managedFilePath(*sourceSection,
        iiFileProvider::Directory(m_drive.sectionPath(*sourceSection)).relativeFilePath(source)) : std::string{};
    const auto refreshModelCatalog = [&](const QString &destination, const QList<QPair<QString, QString>> &group) {
        if (!metadata.empty()) return;
        if (m_drive.sectionForPath(destination) != StoreSection::Models) return;
        QString catalogError;
        const auto models = ModelStore::open(m_drive.rootPath(), &catalogError);
        if (!models) throw std::runtime_error(catalogError.toStdString());
        const auto index = [&](const QString &path) {
            if (!QFileInfo(path).isFile() || iiFileProvider::native::Presentation::isControlFile(detail::nativePath(path).filename())) return;
            if (models->indexAsset(path, &catalogError).isEmpty()) throw std::runtime_error(catalogError.toStdString());
        };
        index(destination);
        for (qsizetype i = 1; i < group.size(); ++i) index(group[i].second);
    };
    std::unique_ptr<RelocationNotice> relocation;
    const auto complete = [&](const QString &destination, bool moved,
                              const QList<QPair<QString, QString>> &group = {}) -> Result {
        try {
        if (moved && relocation) relocation->commit();
        if (moved && legacyTransfer) legacyTransfer->complete(destination);
        if (moved) metadata.relocate(destination);
        else metadata.copyTo(destination);
        for (const auto &companion:companionMetadata) {
            if (moved) companion.first->relocate(companion.second);
            else companion.first->copyTo(companion.second);
        }
        if (!moved) detail::publishCopiedClassifications(m_drive,group);
        openRepository();
        if (!repository) {
            if (moved || directModelCopy) refreshModelCatalog(destination, group);
            return {destination, {}};
        }
        const auto section = m_drive.sectionForPath(destination); if (!section) return failed("The destination left this drive.");
        const auto logical = storage->managedFilePath(*section, iiFileProvider::Directory(m_drive.sectionPath(*section)).relativeFilePath(destination));
        if (moved) {
            repository->relocated(logicalSource, logical, false);
            for (qsizetype i = 1; i < group.size(); ++i) {
                const auto &asset = group[i];
                if (iiFileProvider::native::Presentation::isControlFile(detail::nativePath(asset.first).filename())) continue;
                const auto fromSection = m_drive.sectionForPath(asset.first), toSection = m_drive.sectionForPath(asset.second);
                if (!fromSection || !toSection) continue;
                const auto from = storage->managedFilePath(*fromSection,
                    iiFileProvider::Directory(m_drive.sectionPath(*fromSection)).relativeFilePath(asset.first));
                const auto to = storage->managedFilePath(*toSection,
                    iiFileProvider::Directory(m_drive.sectionPath(*toSection)).relativeFilePath(asset.second));
                if (repository->lookup(from)) repository->relocated(from, to, false);
            }
            refreshModelCatalog(destination, group);
        }
        return {destination, {}};
        } catch (const std::exception &e) {
            return {destination, QStringLiteral("The asset is at %1, but its managed index needs synchronization: %2")
                .arg(destination, QString::fromUtf8(e.what()))};
        }
    };
    // Final deletion verifies any legacy owner before removing its native file,
    // then removes only those guarded histories and catalog entries.
    if (action == Action::Remove) {
        if (!source.startsWith(m_drive.sectionPath(StoreSection::Deleted) + '/')) return failed("Only items in Deleted can be permanently removed.");
        detail::DeletedOrigins origins(m_drive); QString originError;
        if (!origins.lockPaths({source}, &originError)) return failed(originError);
        const auto recorded = origins.find(source);
        if (!recorded.error.isEmpty()) return failed(recorded.error);
        const bool model = !recorded.original.isEmpty() && modelPath(m_drive, recorded.original);
        QList<QPair<QString, QString>> moves; QString moveError;
        // Keep the selected bytes on the same volume until the guarded history
        // update succeeds. A unique hidden name cannot replace another item.
        const auto stagedName=QFileInfo(source).absolutePath()+"/.society-removal-"+
            QUuid::createUuid().toString(QUuid::WithoutBraces)+"-"+QFileInfo(source).fileName();
        if (!assetMoves(source, stagedName, model, &moves, &moveError, true)) return failed(moveError);
        prepareCompanions(moves);
        std::vector<std::unique_ptr<LegacyClassificationTransfer>> legacyCompanions;
        for (qsizetype i=1;i<moves.size();++i) {
            if (iiFileProvider::native::Presentation::isControlFile(detail::nativePath(moves[i].first).filename())) continue;
            DirectoryMetadataOperation directoryOwner(m_drive.rootPath(),moves[i].first);
            if (!directoryOwner.empty()) continue;
            auto owner=std::make_unique<LegacyClassificationTransfer>(m_drive,moves[i].first,true);
            if (owner->hasOwner()) legacyCompanions.push_back(std::move(owner));
        }
        try {
            openRepository();
            const auto removeSelected=[&] {
                std::vector<FilePurgeGuard> guards;
                std::set<std::string> selectedKeys;
                const auto prepare=[&](const std::string &logical) {
                    if (!repository) return;
                    for (auto &guard:repository->prepareFinalDeletion(logical))
                        if (selectedKeys.insert(guard.key).second) guards.push_back(std::move(guard));
                };
                prepare(logicalSource);
                for (qsizetype i = 1; i < moves.size(); ++i) {
                    const auto path = moves[i].first;
                    if (iiFileProvider::native::Presentation::isControlFile(detail::nativePath(path).filename())) continue;
                    if (!path.startsWith(m_drive.sectionPath(StoreSection::Deleted) + '/')) continue;
                    const auto key = storage->managedFilePath(StoreSection::Deleted,
                        iiFileProvider::Directory(m_drive.sectionPath(StoreSection::Deleted)).relativeFilePath(path));
                    prepare(key);
                }
                metadata.erase();
                std::size_t erased=0;
                try {
                    for (const auto &companion:companionMetadata) { companion.first->erase(); ++erased; }
                } catch (...) {
                    while (erased) companionMetadata[--erased].first->restore();
                    metadata.restore(); throw;
                }
                bool originalsRestored=true;
                if (!moveAssets(moves,&moveError,&originalsRestored)) {
                    if (originalsRestored) {
                        while (erased) companionMetadata[--erased].first->restore();
                        metadata.restore();
                    }
                    throw std::runtime_error((originalsRestored ? moveError :
                        QStringLiteral("Could not stage deletion safely; inspect both %1 and %2.").arg(source,stagedName)).toStdString());
                }
                try {
                    if (repository) repository->finalizeDeletion(guards);
                    if (legacyTransfer) legacyTransfer->forgetCatalogs();
                    for (const auto &owner:legacyCompanions) owner->forgetCatalogs();
                } catch (...) {
                    QList<QPair<QString,QString>> restoreMoves;
                    for (auto i=moves.crbegin();i!=moves.crend();++i) restoreMoves.append({i->second,i->first});
                    QString restoreError;bool stagedRestored=true;
                    if (!moveAssets(restoreMoves,&restoreError,&stagedRestored))
                        throw std::runtime_error((QStringLiteral("History update failed and the original remains staged at %1: %2")
                            .arg(stagedName,restoreError)).toStdString());
                    while (erased) companionMetadata[--erased].first->restore();
                    metadata.restore();
                    throw;
                }
                for (const auto &item:moves) {
                    const QFileInfo staged(item.second);
                    if (staged.isSymLink() || staged.isJunction() || (staged.exists() && !removeTree(item.second)))
                        throw std::runtime_error((QStringLiteral("A staged asset remains at %1; deletion requires reconciliation.").arg(item.second)).toStdString());
                }
                std::vector<iiFileProvider::DirectoryMetadataErasure> completed;
                metadata.collectErasures(completed);
                for(const auto &companion:companionMetadata)companion.first->collectErasures(completed);
                if(!completed.empty()) {
                    iiFileProvider::DirectoryMetadataIndex index(detail::nativePath(m_drive.rootPath()),
                        iiFileProvider::DirectoryMetadataIndex::Access::ReadWrite);
                    index.finalizeErasures(completed);
                }
            };
            if (repository) repository->withExclusiveOperation(removeSelected);
            else removeSelected();
            if (!origins.forgetChecked(source)) throw std::runtime_error("The Deleted recovery record could not be removed.");
        } catch (const std::exception &e) {
            return {source, QStringLiteral("Final deletion did not finish; the Deleted origin record remains. Check the item and any staged path before retrying: %1").arg(QString::fromUtf8(e.what()))};
        }
        return {source, {}};
    }
    if (action == Action::Trash) {
        const auto folder = m_drive.sectionPath(StoreSection::Deleted);
        if (!confined(m_drive, folder, true) || !QFileInfo(folder).isDir()) return failed("The Deleted folder is unavailable.");
        if (source.startsWith(folder + '/')) return failed("This item is already in Deleted.");
        detail::DeletedOrigins origins(m_drive); QString originError;
        QString moveError, destination;
        // The journal reservation participates in name selection. Recheck it
        // after acquiring the item's lease so concurrent same-name requests
        // cannot publish or overwrite one another's records.
        for (int attempt = 0; attempt < 10000; ++attempt) {
            const auto choose = [&] {
                return uniqueAssetPath(folder, sourceInfo.fileName(), source, false,
                    sourceSection == StoreSection::Models, &moveError,
                    [&](const QString &path) { return origins.reserved(path); });
            };
            destination = choose();
            if (destination.isEmpty()) break;
            // Also reserve the source's unnumbered name: two requests for the
            // same source must not start separate cross-volume copies.
            const auto sourceReservation = iiFileProvider::Directory(folder).filePath(sourceInfo.fileName());
            if (!origins.lockPaths({sourceReservation, destination}, &originError)) return failed(originError);
            if (choose() == destination) break;
            origins.unlock(); destination.clear();
        }
        if (destination.isEmpty() || !editable(destination))
            return failed(moveError.isEmpty() ? QStringLiteral("The Deleted destination is unavailable.") : moveError);
        QList<QPair<QString, QString>> moves;
        if (!assetMoves(source, destination, sourceSection == StoreSection::Models, &moves, &moveError, true)) return failed(moveError);
        prepareCompanions(moves);
        relocation = std::make_unique<RelocationNotice>(m_drive.rootPath(), source, destination);
        if (!origins.write(destination, source, false, &originError)) return failed(originError);
        bool restored = true; int nativeError = 0;
        if (moveAssets(moves, &moveError, &restored, &nativeError)) {
            if (!origins.write(destination, source, true, &originError)) {
                QList<QPair<QString, QString>> reverse;
                for (auto it = moves.crbegin(); it != moves.crend(); ++it) reverse.append({it->second, it->first});
                if (moveAssets(reverse, nullptr, nullptr)) { origins.forget(destination); return failed(originError); }
                relocation->retain();
                return {destination, originError + " The item remains in Deleted; copy it manually to recover it."};
            }
            return complete(destination, true, moves);
        }
        if (!restored) { relocation->retain(); return {QFileInfo::exists(destination) ? destination : source, moveError}; }
#ifdef Q_OS_MACOS
        // Native Files and private Deleted have separate volumes. Keep a local
        // recovery name until the verified private copy has been published.
        if (nativeError == EXDEV && DiskImage::filesRoot(m_drive.rootPath().toStdString())) {
            if (hasDirectoryMetadata() || (legacyTransfer && legacyTransfer->hasOwner())) {
                origins.forget(destination);
                return failed("Classified files require a verified cross-volume transfer.");
            }
            const auto transferred = detail::transferAssetGroup(moves, copyTree, moveAssets, removeTree,
                [&](QString *error) { return origins.write(destination, source, true, error); });
            if (!transferred.committed) {
                if (transferred.originalsRestored && !QFileInfo::exists(destination)) origins.forget(destination);
                if (!transferred.originalsRestored || QFileInfo::exists(destination)) relocation->retain();
                return {QFileInfo::exists(destination) ? destination : (transferred.originalsRestored ? QString() : source), transferred.error};
            }
            auto result = complete(destination, true, moves);
            if (!transferred.error.isEmpty())
                result.error = result.error.isEmpty() ? transferred.error : result.error + ' ' + transferred.error;
            return result;
        }
#endif
        origins.forget(destination);
        return failed(moveError.isEmpty() ? QStringLiteral("Could not move this item to Deleted.") : moveError);
    }
    if (restoring) {
        const auto deleted = m_drive.sectionPath(StoreSection::Deleted);
        if (!source.startsWith(deleted + '/')) return failed("Only items in Deleted can be restored.");
        StorageMap replica(m_drive);
        if (!replica.isLocalAuthority()) {
            const auto objects = replica.files(StorageMap::logicalPath(m_drive.relativePath(source)));
            if (!objects.isEmpty() && !replica.available(objects))
                return failed("This item is not fully available on this device. Put it back on the Society host.");
        }
        detail::DeletedOrigins origins(m_drive); QString originError;
        if (!origins.lockPaths({source}, &originError)) return failed(originError);
        const auto recorded = origins.find(source);
        if (action == Action::Restore && !recorded.error.isEmpty()) return failed(recorded.error);
        QString original;
        if (action == Action::RestoreTo) {
            if (!confined(m_drive, argument, true) || !QFileInfo(argument).isDir()
                || argument == deleted || argument.startsWith(deleted + '/'))
                return failed("Choose a folder in this Society container outside Deleted.");
            original = iiFileProvider::Directory(argument).filePath(sourceInfo.fileName());
        } else original = recorded.original;
        // Older managed files can recover their path from the native object
        // history. An untracked legacy item has no trustworthy origin.
        if (action == Action::Restore && original.isEmpty() && repositoryAvailable && sourceInfo.isFile()) {
            openRepository();
            if (const auto current = repository->lookup(logicalSource)) {
                // Rename updates filesystem timestamps. Verify the catalog
                // identity and its existing link to this history instead.
                if (!repository->ownsResidentFile(logicalSource))
                    return failed("The older item's original location cannot be verified. Copy it to the desired folder instead.");
                std::uint64_t after = 0;
                for (;;) {
                    const auto page = repository->objects().history(current->key, after, 256);
                    if (page.empty()) break;
                    for (const auto &version : page) {
                        after = version.version;
                        const auto relative = StorageMap::physicalPath(QString::fromStdString(version.path));
                        if (!relative.isEmpty() && !relative.startsWith("Deleted/"))
                            original = m_drive.resolvePath(relative);
                    }
                    if (page.size() < 256) break;
                }
            }
        }
        if (original.isEmpty()) return failed("The original location is unavailable. Choose a destination folder to put this item back.");
        const auto relative = m_drive.relativePath(original);
        if (relative.isEmpty() || relative.startsWith("Deleted/") || m_drive.resolvePath(relative) != original || !editable(original))
            return failed("The original location is unavailable or redirected.");
        const auto parent = QFileInfo(original).absolutePath();
        if (!confined(m_drive, parent, true) || (!QFileInfo(parent).isDir() && !iiFileProvider::Directory().mkpath(parent))
            || !confined(m_drive, parent, true)) return failed("Could not reopen the original folder safely.");
        const bool model = modelPath(m_drive, original);
        QString moveError;
        const auto destination = uniqueAssetPath(parent, QFileInfo(original).fileName(), source, false, model, &moveError);
        if (destination.isEmpty() || !editable(destination))
            return failed(moveError.isEmpty() ? QStringLiteral("The original destination is unavailable.") : moveError);
        QList<QPair<QString, QString>> moves;
        if (!assetMoves(source, destination, model, &moves, &moveError, true)) return failed(moveError);
        prepareCompanions(moves);
        relocation = std::make_unique<RelocationNotice>(m_drive.rootPath(), source, destination);
        QString transferWarning;
        bool restored = true; int nativeError = 0;
        if (!moveAssets(moves, &moveError, &restored, &nativeError)) {
            if (!restored) { relocation->retain(); return {QFileInfo::exists(destination) ? destination : source, moveError}; }
#ifdef Q_OS_MACOS
            if (nativeError == EXDEV && DiskImage::filesRoot(m_drive.rootPath().toStdString())) {
                if (hasDirectoryMetadata() || (legacyTransfer && legacyTransfer->hasOwner()))
                    return failed("Classified files require a verified cross-volume transfer.");
                const auto transferred = detail::transferAssetGroup(moves, copyTree, moveAssets, removeTree,
                    [](QString *) { return true; });
                if (!transferred.committed) {
                    if (!transferred.originalsRestored || QFileInfo::exists(destination)) relocation->retain();
                    return {QFileInfo::exists(destination) ? destination : (transferred.originalsRestored ? QString() : source), transferred.error};
                }
                transferWarning = transferred.error;
            } else
#endif
                return failed(moveError.isEmpty() ? QStringLiteral("Could not restore this item without overwriting another file.") : moveError);
        }
        if (recorded.recordedItem == source || action == Action::RestoreTo) origins.forget(source);
        auto result = complete(destination, true, moves);
        if (!transferWarning.isEmpty())
            result.error = result.error.isEmpty() ? transferWarning : result.error + ' ' + transferWarning;
        return result;
    }
    StorageMap map(m_drive);
    const auto sourceKey = StorageMap::logicalPath(m_drive.relativePath(source));
    const auto keys = map.files(sourceKey);
    // Never move a partial model package and leave its remote children behind.
    if (!keys.isEmpty() && !map.available(keys)) return failed("The selected item is not fully downloaded yet.");
    const auto syncDirectory = m_drive.rootPath() + "/.society-sync";
    if (QFileInfo(syncDirectory).isSymLink() || !iiFileProvider::Directory().mkpath(syncDirectory)) return failed("The Society operation directory is unavailable.");
    iiFileProvider::LockFile lock(syncDirectory + "/operation.lock"); lock.setStaleLockTime(0);
    const bool copy = action == Action::Duplicate || action == Action::Copy;
    std::unique_ptr<iiFileProvider::FileCatalog> destinationCatalog;
    const auto catalogReserved = [&](const QString &path) {
        if (!directModelCopy) return false;
        const auto root = detail::nativePath(m_drive.sectionPath(StoreSection::Models));
        if (!std::filesystem::exists(root / ".iisacc-file-provider/catalog.sqlite3")) return false;
        if (!destinationCatalog)
            destinationCatalog = std::make_unique<iiFileProvider::FileCatalog>(root, iiFileProvider::FileCatalog::Access::ReadOnly);
        const auto relative = iiFileProvider::Directory(m_drive.sectionPath(StoreSection::Models)).relativeFilePath(path);
        if (destinationCatalog->lookupPath(relative.toUtf8().toStdString())) return true;
#ifdef Q_OS_MACOS
        const auto decomposed = relative.normalized(QString::NormalizationForm_D);
        if (decomposed != relative && destinationCatalog->lookupPath(decomposed.toUtf8().toStdString())) return true;
#endif
        return false;
    };
    QString destination;
    const auto parent = QFileInfo(source).absolutePath();
    if (action == Action::Rename) {
        if (argument.isEmpty() || argument.startsWith('.') || argument.contains('/') || argument.contains('\\')
            || argument.contains(':') || argument.contains(QChar::Null)) return failed("Enter a valid file name.");
        destination = iiFileProvider::Directory(parent).filePath(argument);
        if (destination == source) return {source, {}};
    } else {
        const auto folder = action == Action::Copy || action == Action::Move ? argument : parent;
        if (!confined(m_drive, folder, true) || !QFileInfo(folder).isDir()) return failed("Choose a folder in this Society container.");
        if (folder == source || folder.startsWith(source + '/')) return failed("An item cannot be copied into itself.");
        QString moveError;
        destination = action == Action::Move ? iiFileProvider::Directory(folder).filePath(sourceInfo.fileName())
            : uniqueAssetPath(folder, sourceInfo.fileName(), source, action == Action::Duplicate,
                              sourceSection == StoreSection::Models
                                  || (importing && m_drive.sectionForPath(folder) == StoreSection::Models), &moveError, catalogReserved);
        if (destination.isEmpty() && !moveError.isEmpty()) return failed(moveError);
        if (action == Action::Move && destination == source) return {source, {}};
    }
    if (destination.isEmpty() || !editable(destination)) return failed("The destination is unavailable or protected.");
    QList<QPair<QString, QString>> stagedMoves;
    QList<QPair<QString, QString>> copiedAssets;
    QStringList reservedTargets;
    auto cleanup = qScopeGuard([&] { for (const auto &item : stagedMoves) if (QFileInfo::exists(item.first)) removeTree(item.first); });
    if (copy) {
        QString error;
        const bool model = sourceSection == StoreSection::Models
            || (importing && modelPath(m_drive, destination));
        if (!assetMoves(source, destination, model, &copiedAssets, &error, false, &reservedTargets)) return failed(error);
        prepareCompanions(copiedAssets);
        for (const auto &asset : copiedAssets) {
            const auto stage = QFileInfo(asset.second).absolutePath() + "/.society-copy-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
            stagedMoves.append({stage, asset.second});
            if (!copyTree(asset.first, stage, &error)) return failed(error);
        }
    }
    if (!acquireOperationLock(lock, stop)) return failed(operationLockError(lock, stop));
    if ((importing ? QFileInfo(source).canonicalFilePath() != source : !editable(source)) || !QFileInfo::exists(source)) return failed("The selected item changed. Try again.");
    if (!editable(destination) || QFileInfo::exists(destination) || QFileInfo(destination).isSymLink()) return failed("An item with that name already exists.");
    if (copy) for (const auto &path : reservedTargets) {
        const QFileInfo target(path);
        if (target.exists() || target.isSymLink() || target.isJunction())
            return failed("An asset or its metadata already exists at the destination.");
    }
    if (!copy) relocation = std::make_unique<RelocationNotice>(m_drive.rootPath(), source, destination);
    std::unique_ptr<detail::DeletedOrigins> origins;
    detail::DeletedOrigins::Lookup recorded;
    QString trackedOriginal, originError;
    const auto deletedFolder = m_drive.sectionPath(StoreSection::Deleted);
    if ((action == Action::Rename || action == Action::Move) && source.startsWith(deletedFolder + '/')) {
        origins = std::make_unique<detail::DeletedOrigins>(m_drive);
        QStringList locked{source};
        if (destination.startsWith(deletedFolder + '/')) locked.append(destination);
        if (!origins->lockPaths(locked, &originError)) return failed(originError);
        recorded = origins->find(source);
        if (!recorded.error.isEmpty()) return failed(recorded.error);
        if (!recorded.original.isEmpty() && destination.startsWith(deletedFolder + '/')) {
            trackedOriginal = iiFileProvider::Directory(QFileInfo(recorded.original).absolutePath()).filePath(QFileInfo(destination).fileName());
            if (!origins->write(destination, trackedOriginal, false, &originError)) return failed(originError);
        }
    }
    QList<QPair<QString, QString>> movedGroup;
    if (!copy) {
        const bool model = sourceSection == StoreSection::Models
            || (origins && !recorded.original.isEmpty() && modelPath(m_drive, recorded.original));
        QString moveError;
        if (!assetMoves(source, destination, model, &movedGroup, &moveError, true, &reservedTargets)) return failed(moveError);
        prepareCompanions(movedGroup);
        for (const auto &path : reservedTargets) {
            const QFileInfo target(path);
            if (target.exists() || target.isSymLink() || target.isJunction())
                return failed("An asset or its metadata already exists at the destination.");
        }
        bool restored = true;
        if (!m_drive.isReady() || !moveAssets(movedGroup, &moveError, &restored)) {
            if (!trackedOriginal.isEmpty() && restored) origins->forget(destination);
            if (!restored) relocation->retain();
            return restored ? failed(moveError.isEmpty() ? QStringLiteral("The Society drive is unavailable.") : moveError)
                            : Result{QFileInfo::exists(destination) ? destination : source, moveError};
        }
    } else {
        QString moveError; bool restored = true;
        if (!moveAssets(stagedMoves, &moveError, &restored))
            return restored ? failed(moveError) : Result{QFileInfo::exists(destination) ? destination : source, moveError};
    }
    if (!trackedOriginal.isEmpty() && !origins->write(destination, trackedOriginal, true, &originError)) {
        QList<QPair<QString, QString>> reverse;
        for (auto it = movedGroup.crbegin(); it != movedGroup.crend(); ++it) reverse.append({it->second, it->first});
        if (moveAssets(reverse, nullptr, nullptr)) { origins->forget(destination); return failed(originError); }
        if (relocation) relocation->retain();
        return {destination, originError + " The renamed item remains in Deleted; copy it manually to recover it."};
    }
    if (origins && recorded.recordedItem == source) origins->forget(source);
    stagedMoves.clear(); return complete(destination, !copy, copy ? copiedAssets : movedGroup);
    } catch (const std::exception &error) { return failed(QString::fromUtf8(error.what())); }
}
}
