#include "SharedStorage.h"
#include "StorageMap.h"
#include "src/CompanionRecovery.h"
#include "src/LegacyClassificationMigration.h"
#include "src/FileTreePaths.h"
#include <iiFileProviderDevice.h>
#include <ObjectSource.h>
#include <DirectoryMetadataIndex.h>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSysInfo>
#include <algorithm>
#include <array>
#include <stdexcept>

namespace iiSocietyContainer {
using namespace iiFileProvider;
namespace {
std::string utf8(const QString &value) { return value.toUtf8().toStdString(); }
QString qtext(const std::string &value) { return QString::fromUtf8(value); }
QString number(std::uint64_t value) { return QString::number(value); }
std::uint64_t unsignedValue(const QJsonValue &value, std::uint64_t fallback = 0) {
    if (value.isUndefined()) return fallback;
    bool ok = false; const auto parsed = value.toVariant().toString().toULongLong(&ok);
    if (!ok || parsed > std::uint64_t(INT64_MAX)) throw std::runtime_error("Invalid search counter."); return parsed;
}
std::string stringValue(const QJsonValue &value) {
    if (!value.isString()) throw std::runtime_error("Search fields require strings."); return utf8(value.toString());
}
std::vector<std::string> strings(const QJsonValue &value) {
    if (value.isUndefined()) return {};
    if (!value.isArray()) throw std::runtime_error("Search terms require an array.");
    std::vector<std::string> result; for (const auto &v : value.toArray()) result.push_back(stringValue(v)); return result;
}
/// Register a selected native asset without capturing its payload. Existing
/// private classifications remain under their verified legacy catalog owner;
/// newly observed assets receive a directory-owned metadata document.
void recordMetadata(const SharedStorage &storage, StoreSection section, const QString &relative,
                    std::stop_token stop) {
    if (stop.stop_requested()) throw std::runtime_error("file recording cancelled");
    QString error;
    const auto path = storage.filePath(section, relative, &error);
    if (path.isEmpty() || relative.isEmpty()) throw std::runtime_error(error.isEmpty() ? "Choose a resident file." : utf8(error));
    const auto root = detail::nativePath(storage.drive().rootPath());
    if (FileRepository::requiresLegacyMigration(root))
        throw std::runtime_error("Legacy file history requires offline migration before recording.");
    const auto native = detail::nativePath(path);
    const auto sectionRoot = detail::nativePath(storage.drive().sectionPath(section));
    const auto logical = storage.managedFilePath(section, relative);
    const auto catalogRelative = logical.substr(logical.find('/') + 1);
    auto privateDocument = FileRepository::classificationDirectory(root, utf8(storeSectionKey(section))) /
                           native.lexically_relative(sectionRoot);
    privateDocument += ".iisacc.json";
    std::error_code problem;
    const auto status = std::filesystem::symlink_status(privateDocument, problem);
    if (problem && problem != std::errc::no_such_file_or_directory) throw std::runtime_error(problem.message());
    if (std::filesystem::exists(status) || std::filesystem::is_symlink(status)) {
        if (std::filesystem::is_symlink(status) || !std::filesystem::is_regular_file(status))
            throw std::runtime_error("The existing classification is redirected.");
        FileCatalog catalog(sectionRoot, FileCatalog::Access::Create,
                            FileRepository::classificationDirectory(root, utf8(storeSectionKey(section))));
        const auto previous = catalog.lookupPath(catalogRelative);
        if (!previous || !catalog.matchesIdentity(previous->key, catalogRelative) ||
            FileCatalog::classificationOwnerAt(native, privateDocument) != previous->key)
            throw std::runtime_error("The existing classification owner cannot be verified.");
        const auto updated = catalog.registerFile(catalogRelative);
        if (!updated.metadataWritten) throw std::runtime_error(updated.metadataError);
        return;
    }
    // The catalog can retain ownership after its sidecar was removed or its
    // file was renamed externally. Do not assign a second metadata owner.
    const auto catalogPath = sectionRoot / ".iisacc-file-provider" / "catalog.sqlite3";
    problem.clear();
    const auto catalogStatus = std::filesystem::symlink_status(catalogPath, problem);
    if (problem && problem != std::errc::no_such_file_or_directory) throw std::runtime_error(problem.message());
    if (std::filesystem::exists(catalogStatus) || std::filesystem::is_symlink(catalogStatus)) {
        FileCatalog catalog(sectionRoot, FileCatalog::Access::ReadOnly,
                            FileRepository::classificationDirectory(root, utf8(storeSectionKey(section))));
        const auto existing=catalog.lookupPath(catalogRelative);
        const auto byIdentity=catalog.lookupIdentity(catalogRelative);
        if (existing || byIdentity) {
            if (!existing || !byIdentity || existing->key!=byIdentity->key ||
                !catalog.matchesIdentity(existing->key,catalogRelative))
                throw std::runtime_error("The existing catalog owner requires classification reconciliation.");
            auto adjacent=native; adjacent += ".iisacc.json";
            if (FileCatalog::classificationOwnerAt(native,adjacent)!=existing->key)
                throw std::runtime_error("The existing catalog sidecar cannot be verified.");
            const auto supplied=QJsonDocument::fromJson(QByteArray::fromStdString(
                FileCatalog::classificationDocumentAt(native,adjacent))).object();
            const auto expected=QJsonDocument::fromJson(QByteArray::fromStdString(catalog.metadataDocument(existing->key))).object();
            if (supplied.value("revision")!=expected.value("revision") || supplied.value("metadata")!=expected.value("metadata") ||
                supplied.value("collections")!=expected.value("collections"))
                throw std::runtime_error("The existing catalog sidecar differs from its owner.");
            return;
        }
    }
    if (std::filesystem::exists(FileRepository::packagePath(root) / "objects.sqlite3")) {
        const auto repository = storage.fileRepository({}, FileRepository::Access::ReadOnly);
        if (repository->lookup(logical))
            throw std::runtime_error("The existing file history requires classification reconciliation.");
    }
    const auto addressBytes = native.lexically_relative(root).generic_u8string();
    const std::string address(reinterpret_cast<const char *>(addressBytes.data()), addressBytes.size());
    DirectoryMetadataIndex index(root, DirectoryMetadataIndex::Access::Create);
    if (stop.stop_requested()) throw std::runtime_error("file recording cancelled");
    (void)index.observeAsset(address);
}
QJsonObject row(const ObjectRecord &file) {
    return {{"objectKey", qtext(file.key)}, {"path", qtext(file.path)}, {"version", number(file.version)},
        {"sessionKey", qtext(file.sessionKey)}, {"sha256", qtext(file.sha256)}, {"size", number(file.size)}};
}
QJsonObject cursorJson(const FileCursor &cursor) {
    return {{"catalog", qtext(cursor.catalog)}, {"revision", number(cursor.revision)},
        {"afterIndex", number(cursor.afterIndex)}, {"filter", qtext(cursor.filter)}};
}
QJsonObject cursorJson(const OntologyCursor &cursor) {
    return {{"revision", number(cursor.revision)}, {"fileSequence", number(cursor.fileSequence)},
        {"afterIndexKey", number(cursor.afterIndexKey)}, {"fingerprint", qtext(cursor.fingerprint)}};
}
/// Split query and metadata into case-insensitive Unicode word prefixes. The
/// local projection is read on demand and is never persisted into SQLite.
QStringList searchWords(const QString &value) {
    const auto normalized=value.normalized(QString::NormalizationForm_D).toCaseFolded();
    static const QRegularExpression marks(QStringLiteral("\\p{M}+"), QRegularExpression::UseUnicodePropertiesOption);
    static const QRegularExpression words(QStringLiteral("[\\p{L}\\p{N}]+"), QRegularExpression::UseUnicodePropertiesOption);
    auto clean=normalized; clean.remove(marks);
    QStringList result; auto matches=words.globalMatch(clean);
    while (matches.hasNext()) result.append(matches.next().captured());
    return result;
}
/// Match the ordinary catalog filters against a validated sidecar document.
bool matchesDirectoryMetadata(const QString &relative,const QJsonObject &document,const FileFilter &filter) {
    const auto metadata=document.value("metadata").toObject();
    const auto prefix=qtext(filter.pathPrefix);
    if (!prefix.isEmpty() && relative!=prefix && !relative.startsWith(prefix+'/')) return false;
    const auto rating=metadata.value("rating").toInt();
    if (filter.minimumRating && rating<int(*filter.minimumRating)) return false;
    constexpr std::array<const char *,8> colors{"none","red","orange","yellow","green","blue","purple","gray"};
    if (!filter.colors.empty() && metadata.value("color").toString()!=colors.at(std::size_t(filter.colors.front()))) return false;
    QStringList keywords;
    for (const auto &value:metadata.value("keywords").toArray()) keywords.append(value.toString().normalized(QString::NormalizationForm_C).toCaseFolded());
    for (const auto &term:filter.allKeywords) if (!keywords.contains(qtext(term).normalized(QString::NormalizationForm_C).toCaseFolded())) return false;
    if (!filter.collections.empty()) {
        bool found=false; const auto members=metadata.value("collections").toArray();
        for (const auto &term:filter.collections) for (const auto &value:members) if (value.toString()==qtext(term)) found=true;
        if (!found) return false;
    }
    const auto fields=metadata.value("fields").toObject();
    for (const auto &[key,value]:filter.fields) if (fields.value(qtext(key)).toString()!=qtext(value)) return false;
    if (!filter.text.empty()) {
        const auto wanted=searchWords(qtext(filter.text));
        if (wanted.isEmpty() || wanted.size()>32) throw std::runtime_error("Search needs one to 32 word prefixes.");
        QString text=relative+' '+metadata.value("title").toString()+' '+metadata.value("description").toString();
        for (const auto &value:metadata.value("keywords").toArray()) text+=' '+value.toString();
        for (auto it=fields.begin();it!=fields.end();++it) text+=' '+it.key()+' '+it.value().toString();
        const auto available=searchWords(text);
        for (const auto &word:wanted) {
            bool found=false; for (const auto &candidate:available) if (candidate.startsWith(word)) {found=true;break;}
            if (!found) return false;
        }
    }
    return true;
}
OntologyValue ontologyValue(const QJsonObject &value) {
    const auto kind = value.value("kind").toString();
    if (kind == "text") return OntologyValue::text(stringValue(value.value("value")));
    if (kind == "integer") {
        bool ok = false; const auto n = value.value("value").toVariant().toString().toLongLong(&ok);
        if (!ok) throw std::runtime_error("Invalid ontology integer."); return OntologyValue::integer(n);
    }
    if (kind == "real" && value.value("value").isDouble()) return OntologyValue::real(value.value("value").toDouble());
    if (kind == "boolean" && value.value("value").isBool()) return OntologyValue::boolean(value.value("value").toBool());
    if (kind == "file" || kind == "entity") return OntologyValue::resource({kind == "file" ? OntologyResourceKind::File : OntologyResourceKind::Entity, stringValue(value.value("key"))});
    throw std::runtime_error("Unknown typed ontology value.");
}
}
std::unique_ptr<FileRepository> SharedStorage::fileRepository(FileRepositoryContext context, FileRepository::Access access) const {
    return fileRepository(std::move(context), access, FileRepository::Intent::Interactive);
}
std::unique_ptr<FileRepository> SharedStorage::fileRepository(FileRepositoryContext context, FileRepository::Access access,
                                                              FileRepository::Intent intent) const {
    if (!m_drive.isReady()) throw std::runtime_error("The Society drive is not ready.");
    if (context.work.application.empty()) context.work.application = utf8(QCoreApplication::applicationName().isEmpty() ? QStringLiteral("Society") : QCoreApplication::applicationName());
    if (context.work.applicationVersion.empty()) context.work.applicationVersion = utf8(QCoreApplication::applicationVersion());
    const auto repositoryId = m_drive.storageIdentifier();
    if (context.work.project.empty()) context.work.project = utf8(repositoryId);
    if (context.device.empty()) context.device = utf8(QSysInfo::machineHostName());
    std::vector<FileRepositorySection> sections;
    for (const auto section : m_drive.sections()) sections.push_back({utf8(storeSectionKey(section)), detail::nativePath(m_drive.sectionPath(section))});
    const auto pinned = m_drive;
    return std::make_unique<FileRepository>(detail::nativePath(m_drive.rootPath()), utf8(repositoryId),
        std::move(sections), std::move(context), access, [pinned] { return pinned.isReady(); }, intent);
}
std::string SharedStorage::managedFilePath(StoreSection section, const QString &relative) const {
    QString error; const auto path = filePath(section, relative, &error);
    if (path.isEmpty() || relative.isEmpty()) throw std::runtime_error("Choose an available public file path.");
    const auto root = detail::nativePath(m_drive.sectionPath(section));
    auto native = detail::nativePath(path);
    if (QFileInfo(path).exists()) {
        const auto entry = FileTree(root).entry(detail::nativePath(relative));
        if (!entry) throw std::runtime_error("The native file spelling is unavailable."); native = entry.value->path;
    } else native = std::filesystem::canonical(native.parent_path()) / native.filename();
    const auto text = native.lexically_relative(root).generic_u8string();
    return utf8(storeSectionKey(section)) + '/' + std::string(text.begin(), text.end());
}
bool SharedStorage::recordFile(StoreSection section, const QString &relative, QString *error, FileRepositoryContext context) const {
    return recordFile(section, relative, error, std::move(context), {});
}
bool SharedStorage::recordFile(StoreSection section, const QString &relative, QString *error, FileRepositoryContext context, std::stop_token stop) const {
    try {
        (void)context;
        recordMetadata(*this, section, relative, stop);
        if (error) error->clear(); return true;
    } catch (const std::exception &e) { if (error) *error = QString::fromUtf8(e.what()); return false; }
}
bool SharedStorage::recordFileForUserJob(StoreSection section, const QString &relative, QString *error,
                                         FileRepositoryContext context, std::stop_token stop) const {
    try {
        (void)context;
        recordMetadata(*this, section, relative, stop);
        if (error) error->clear(); return true;
    } catch (const std::exception &e) { if (error) *error = QString::fromUtf8(e.what()); return false; }
}
bool SharedStorage::reconcileFiles(QString *error, std::stop_token stop) const {
    try {
        if (stop.stop_requested()) throw std::runtime_error("file reconciliation cancelled");
        if (!m_drive.isReady()) throw std::runtime_error("The Society drive is not ready.");
        const auto root=detail::nativePath(m_drive.rootPath());
        // Only the local authority may infer deletions from its filesystem.
        // Replicas can be incomplete or temporarily offline and must wait for
        // the host's authenticated deletion and metadata synchronization.
        const auto reconcileDirectoryMetadata=[&] {
            if (!StorageMap(m_drive).isLocalAuthority()) return;
            const auto indexPath=root/".iisacc-file-provider"/"metadata-paths.sqlite3";
            std::error_code indexError;const auto indexStatus=std::filesystem::symlink_status(indexPath,indexError);
            if(indexError && indexError!=std::errc::no_such_file_or_directory)throw std::runtime_error(indexError.message());
            if(!std::filesystem::exists(indexStatus) && !std::filesystem::is_symlink(indexStatus))return;
            if(std::filesystem::is_symlink(indexStatus) || !std::filesystem::is_regular_file(indexStatus))
                throw std::runtime_error("The directory metadata index is redirected.");
            std::vector<std::string> sections;
            for(const auto section:m_drive.sections()) {
                const auto relative=detail::nativePath(m_drive.sectionPath(section)).lexically_relative(root).generic_u8string();
                sections.emplace_back(reinterpret_cast<const char *>(relative.data()),relative.size());
            }
            DirectoryMetadataIndex index(root,DirectoryMetadataIndex::Access::ReadWrite);
            (void)index.reconcileMissing(sections,stop);
        };
        const auto database=FileRepository::packagePath(root)/"objects.sqlite3";
        std::error_code problem;const auto status=std::filesystem::symlink_status(database,problem);
        if (problem && problem!=std::errc::no_such_file_or_directory) throw std::runtime_error(problem.message());
        if (!std::filesystem::exists(status) && !std::filesystem::is_symlink(status)) {
            // New containers are observed lazily by the directory metadata
            // owner; routine reconciliation must not create a legacy store.
            if (FileRepository::requiresLegacyMigration(root))
                throw std::runtime_error("Legacy file history requires offline migration before reconciliation.");
            reconcileDirectoryMetadata();
            // A section catalog can predate directory-owned metadata even when
            // no ObjectStore exists. Isolate its conflicting sidecars using the
            // classification owner directly; do not create a payload store.
            bool hasLegacyCatalog=false;
            for(const auto section:m_drive.sections()) {
                const auto path=detail::nativePath(m_drive.sectionPath(section))/".iisacc-file-provider"/"catalog.sqlite3";
                std::error_code catalogError;const auto catalogStatus=std::filesystem::symlink_status(path,catalogError);
                if(catalogError && catalogError!=std::errc::no_such_file_or_directory)throw std::runtime_error(catalogError.message());
                if(std::filesystem::is_symlink(catalogStatus) ||
                   (std::filesystem::exists(catalogStatus) && !std::filesystem::is_regular_file(catalogStatus)))
                    throw std::runtime_error("The legacy classification catalog is redirected.");
                hasLegacyCatalog |= std::filesystem::is_regular_file(catalogStatus);
            }
            if(hasLegacyCatalog && StorageMap(m_drive).isLocalAuthority()) {
                auto warnings=detail::isolateLegacyClassifications(m_drive,stop,false);
                warnings.append(detail::isolateLegacyClassifications(m_drive,stop,true));
                if(stop.stop_requested())throw std::runtime_error("file reconciliation cancelled");
                if(!warnings.isEmpty())throw std::runtime_error(warnings.join('\n').toStdString());
            }
            if (error) error->clear(); return true;
        }
        if (std::filesystem::is_symlink(status) || !std::filesystem::is_regular_file(status))
            throw std::runtime_error("The legacy object database is redirected.");
        std::atomic_bool cancelled{stop.stop_requested()};
        std::stop_callback onStop(stop, [&] { cancelled.store(true); });
        QStringList warnings = detail::isolateLegacyClassifications(m_drive, stop, false);
        FileRepositoryContext context; context.description = "Native file intake";
        fileRepository(std::move(context), FileRepository::Access::ReadWrite, FileRepository::Intent::Background)->reconcile(stop);
        QStringList repairWarnings; (void)repairModelCompanions(&repairWarnings, &cancelled, stop);
        for (const auto &warning : repairWarnings)
            if (!warning.contains(".iisacc.json", Qt::CaseInsensitive)) warnings.append(warning);
        warnings.append(detail::isolateLegacyClassifications(m_drive, stop, true));
        if (cancelled.load()) throw std::runtime_error("file reconciliation cancelled");
        if (!warnings.isEmpty()) throw std::runtime_error(warnings.join('\n').toStdString());
        reconcileDirectoryMetadata();
        if (error) error->clear(); return true;
    } catch (const std::exception &e) { if (error) *error = QString::fromUtf8(e.what()); return false; }
}
QStringList SharedStorage::repairModelCompanions(QStringList *errors, const std::atomic_bool *cancelled) const {
    return repairModelCompanions(errors, cancelled, {});
}
QStringList SharedStorage::repairModelCompanions(QStringList *errors, const std::atomic_bool *cancelled, std::stop_token stop) const {
    if (errors) errors->clear();
    QStringList repaired;
    if (!m_drive.isReady()) { if (errors) errors->append(QStringLiteral("The Society drive is unavailable.")); return repaired; }
    if (!StorageMap(m_drive).isLocalAuthority()) return repaired;
    const auto root = m_drive.sectionPath(StoreSection::Models);
    if (!QFileInfo::exists(root + "/.iisacc-file-provider/catalog.sqlite3"))
        return detail::repairModelCompanions(m_drive, {}, errors, cancelled, stop);
    try {
        auto repository = fileRepository({}, FileRepository::Access::ReadWrite, FileRepository::Intent::Background);
        while (!stop.stop_requested() && !(cancelled && cancelled->load())) {
            QStringList warnings;
            const bool complete = repository->tryBackgroundOperation([&](std::stop_token token) {
                iiFileProvider::LockFile lock(root + "/.society-models.lock");
                QElapsedTimer timer; timer.start();
                while (!token.stop_requested() && !(cancelled && cancelled->load()) && !lock.tryLock(50)) {
                    if (timer.elapsed() >= 5000) { warnings.append(QStringLiteral("Another process is organizing Models.")); return; }
                }
                if (token.stop_requested() || (cancelled && cancelled->load())) return;
                QString error; const auto aliases = detail::modelRecoveryAliases(m_drive, &error);
                if (!error.isEmpty()) { warnings.append(error); return; }
                repaired.append(detail::repairModelCompanions(m_drive, aliases, &warnings, cancelled, token));
            }, stop);
            if (complete) { if (errors) errors->append(warnings); break; }
        }
    } catch (const std::exception &e) { if (errors) errors->append(QString::fromUtf8(e.what())); }
    return repaired;
}
QJsonObject SharedStorage::fileTracking(StoreSection section, const QString &relative, QString *error) const {
    try {
        if (filePath(section, relative, error).isEmpty()) return {};
        const auto repositoryId = m_drive.storageIdentifier();
        const auto logical = managedFilePath(section, relative);
        // A directory-owned record has no ObjectStore RAW or captured version.
        // Read only its selected sidecar and expose a hash only while current.
        const auto containerRoot=detail::nativePath(m_drive.rootPath());
        const auto indexPath=containerRoot/".iisacc-file-provider"/"metadata-paths.sqlite3";
        std::error_code statusError;
        const auto indexStatus=std::filesystem::symlink_status(indexPath,statusError);
        if (statusError && statusError!=std::errc::no_such_file_or_directory) throw std::runtime_error(statusError.message());
        if (std::filesystem::exists(indexStatus) || std::filesystem::is_symlink(indexStatus)) {
            DirectoryMetadataIndex index(containerRoot,DirectoryMetadataIndex::Access::ReadOnly);
            const auto native=detail::nativePath(filePath(section,relative));
            const auto addressBytes=native.lexically_relative(containerRoot).generic_u8string();
            const std::string address(reinterpret_cast<const char *>(addressBytes.data()),addressBytes.size());
            if (index.contains(address)) {
                std::optional<std::string> document;
                try { document=index.read(address); }
                catch (const std::exception &e) {
                    if (error) *error=QString::fromUtf8(e.what());
                    return {{"status","pending"},{"resourceStatus","stale"}};
                }
                if (!document) throw std::runtime_error("The directory metadata is unavailable.");
                const auto metadata=QJsonDocument::fromJson(QByteArray::fromStdString(*document)).object();
                if (metadata.value("nativeIdentity").toString().isEmpty())
                    throw std::runtime_error("The directory metadata owner is not verified.");
                auto privateDocument=FileRepository::classificationDirectory(containerRoot,utf8(storeSectionKey(section)))/
                    native.lexically_relative(detail::nativePath(m_drive.sectionPath(section)));
                privateDocument += ".iisacc.json";
                statusError.clear();const auto privateStatus=std::filesystem::symlink_status(privateDocument,statusError);
                if ((statusError && statusError!=std::errc::no_such_file_or_directory) ||
                    std::filesystem::exists(privateStatus) || std::filesystem::is_symlink(privateStatus))
                    throw std::runtime_error("Multiple classification owners require reconciliation.");
                const auto package=FileRepository::packagePath(containerRoot);
                if (std::filesystem::exists(package/"objects.sqlite3")) {
                    const auto legacy=fileRepository({},FileRepository::Access::ReadOnly);
                    if (legacy->lookup(logical)) throw std::runtime_error("Multiple file owners require reconciliation.");
                }
                const auto state=index.inspectAsset(address);
                const auto hash=index.currentHash(address);
                const auto checked=index.inspectAsset(address);
                if (state.identity!=checked.identity || state.contentVersion!=checked.contentVersion)
                    throw std::runtime_error("The file changed during metadata inspection.");
                const auto hashStatus=hash?QStringLiteral("current"):
                    metadata.contains("contentDigest")?QStringLiteral("stale"):QStringLiteral("pending");
                QJsonObject hashes;if (hash)hashes.insert("sha256",qtext(*hash));
                const auto key=metadata.value("fileKey").toString();
                if (key.isEmpty())throw std::runtime_error("The directory metadata identity is unavailable.");
                if (error)error->clear();
                return {{"status","ready"},{"provider","iiFileProvider"},{"catalogKey",key},
                    {"path",qtext(logical)},{"size",number(state.size)},{"resourceStatus","directory-metadata-only"},
                    {"hashStatus",hashStatus},{"metadata",metadata.value("metadata").toObject()},
                    {"collections",metadata.value("collections").toArray()},
                    {"resource",QJsonObject{{"id",key},{"containerId",repositoryId},{"location",qtext(logical)},
                        {"contentRevisionStatus",hash?"current-hash":"unavailable"},{"hashes",hashes}}}};
            }
        }
        const auto catalogTracking = [&]() -> QJsonObject {
            const auto root = detail::nativePath(m_drive.sectionPath(section));
            if (!std::filesystem::exists(root / ".iisacc-file-provider/catalog.sqlite3")) return {{"status", "pending"}};
            FileCatalog catalog(root, FileCatalog::Access::ReadOnly);
            const auto catalogPath = logical.substr(logical.find('/') + 1);
            auto file = catalog.lookupPath(catalogPath);
#ifdef Q_OS_MACOS
            // Existing catalogs can contain either macOS spelling; native
            // identity is still checked below before returning the resource.
            if (!file) {
                const auto composed = qtext(catalogPath).normalized(QString::NormalizationForm_C).toUtf8().toStdString();
                if (composed != catalogPath) file = catalog.lookupPath(composed);
            }
#endif
            if (!file) return {{"status", "pending"}};
            // Recheck the native identity without confusing a changed working
            // copy or preview xattr with a different logical resource.
            FileChunk current;
            try { current = catalog.read(file->key, 0, 1); }
            catch (const std::exception &) { return {{"status", "pending"}, {"resourceStatus", "stale"}}; }
            if (error) error->clear();
            return {{"status", "ready"}, {"provider", "iiFileProvider"}, {"catalogKey", qtext(file->key)},
                {"path", qtext(logical)}, {"size", number(current.size)}, {"resourceStatus", "working-copy-only"},
                {"catalogStatus", current.contentVersion == file->contentVersion ? "current" : "refresh-needed"},
                {"resource", QJsonObject{{"id", qtext(file->key)}, {"containerId", repositoryId},
                    {"location", qtext(logical)}, {"contentRevisionStatus", "uncommitted"}}}};
        };
        if (!std::filesystem::exists(FileRepository::packagePath(detail::nativePath(m_drive.rootPath())))) return catalogTracking();
        auto repository = fileRepository({}, FileRepository::Access::ReadOnly);
        const auto current = repository->lookup(logical);
        if (!current) return catalogTracking();
        const auto original = repository->original(current->key);
        const auto work = repository->objects().workSession(current->sessionKey);
        auto result = row(*current); result.insert("status", "ready"); result.insert("provider", "iiFileProvider");
        if (ObjectSource::inspect(detail::nativePath(filePath(section, relative))).stamp != current->sourceStamp) result.insert("status", "pending");
        result.insert("rawKey", qtext(original.record.key)); result.insert("rawVersion", number(original.record.version));
        result.insert("originalName", qtext(original.metadata.originalName)); result.insert("originalSha256", qtext(original.record.sha256));
        result.insert("application", qtext(work.context.application)); result.insert("document", qtext(work.context.document));
        result.insert("sessionDescription", qtext(work.session.description));
        result.insert("sessionStartedAtNs", QString::number(work.session.startedAtNs));
        result.insert("ontologyRevision", number(repository->ontology().revision()));
        if (const auto resource = repository->resource(current->path)) {
            QJsonObject hashes;
            for (const auto &[key, value] : resource->hashes) hashes.insert(qtext(key), qtext(value));
            QJsonObject attributes;
            for (const auto &[key, value] : resource->attributes) attributes.insert(qtext(key), qtext(value));
            QJsonArray jobs, revisions, replicas, publications;
            for (const auto &id : resource->jobIds) jobs.append(qtext(id));
            for (const auto &revision : resource->contentRevisionHistory) revisions.append(qtext(revision));
            const auto append = [](QJsonArray &items, const auto &relations) {
                for (const auto &relation : relations)
                    items.append(QJsonObject{{"id", qtext(relation.id)}, {"contentRevision", qtext(relation.revision)},
                        {"locator", qtext(relation.locator)}, {"verification", "unverified"}});
            };
            append(replicas, resource->replicas); append(publications, resource->publications);
            const auto entitlement = QJsonDocument::fromJson(QByteArray::fromStdString(resource->entitlementJson));
            if (!entitlement.isObject()) throw std::runtime_error("Stored resource entitlement is invalid.");
            result.insert("resource", QJsonObject{{"id", qtext(resource->id)}, {"containerId", qtext(resource->containerId)}, {"contentRevision", qtext(resource->contentRevision)},
                {"location", qtext(resource->location)}, {"hashes", hashes}, {"attributes", attributes}, {"jobIds", jobs},
                {"contentRevisionHistory", revisions}, {"entitlement", entitlement.object()},
                {"entitlementFileStatus", qtext(resource->entitlementFileStatus)},
                {"replicas", replicas}, {"publications", publications}});
        } else result.insert("resourceStatus", "pending");
        if (error) error->clear(); return result;
    } catch (const std::exception &e) { if (error) *error = QString::fromUtf8(e.what()); return {}; }
}
QJsonObject SharedStorage::searchFiles(const QJsonObject &request, QString *error) const {
    try {
        if (!m_drive.isReady()) throw std::runtime_error("The Society drive is not ready.");
        std::unique_ptr<FileRepository> repository;
        if (std::filesystem::exists(FileRepository::packagePath(detail::nativePath(m_drive.rootPath()))))
            repository = fileRepository({}, FileRepository::Access::ReadOnly);
        const auto limit = unsignedValue(request.value("limit"), 256);
        if (!limit || limit > 1024) throw std::runtime_error("Search limit must be 1 to 1024.");
        const auto cursor = request.value("cursor").toObject(); QJsonArray files; QJsonObject next;
        const bool byAttribute = request.contains("resourceAttribute");
        const bool semantic = byAttribute || request.contains("classKey") || request.contains("conditions") || request.contains("directory");
        if (!repository && semantic)
            return {{"files", QJsonArray{}}, {"pending", true}};
        if (semantic) {
            if (byAttribute && (!request.value("resourceAttribute").isObject() || request.contains("classKey") ||
                request.contains("conditions") || request.contains("directory") || request.contains("includeSubclasses") ||
                request.contains("section") || request.contains("pathPrefix") || request.contains("fields")))
                throw std::runtime_error("Resource attribute search requires one key/value and cannot be combined with other search modes.");
            if (request.contains("directory") && (request.contains("classKey") || request.contains("conditions")))
                throw std::runtime_error("A saved semantic directory already owns its query.");
            if (request.contains("conditions") && !request.value("conditions").isArray()) throw std::runtime_error("Ontology conditions require an array.");
            if (request.contains("text") || request.contains("keywords") || request.contains("minimumRating") || request.contains("color") || request.contains("collections"))
                throw std::runtime_error("Use typed ontology conditions to combine semantic classification filters.");
            OntologyQuery query; query.classKey = utf8(request.value("classKey").toString(qtext(FileRepository::fileClass)));
            query.includeSubclasses = request.value("includeSubclasses").toBool(true);
            for (const auto &condition : request.value("conditions").toArray()) {
                if (!condition.isObject()) throw std::runtime_error("Invalid ontology condition.");
                const auto value = condition.toObject(); OntologyCondition entry; entry.propertyKey = stringValue(value.value("property"));
                if (value.contains("equals")) entry.equals = ontologyValue(value.value("equals").toObject()); query.conditions.push_back(entry);
            }
            OntologyCursor from;
            if (!cursor.isEmpty()) from = {unsignedValue(cursor.value("revision")), std::int64_t(unsignedValue(cursor.value("fileSequence"))),
                std::int64_t(unsignedValue(cursor.value("afterIndexKey"))), stringValue(cursor.value("fingerprint"))};
            OntologyPage page;
            if (byAttribute) {
                const auto attribute = request.value("resourceAttribute").toObject();
                page = repository->findResourceAttribute(stringValue(attribute.value("key")), stringValue(attribute.value("value")), from, limit);
            } else page = request.contains("directory") ? repository->ontology().listDirectory(stringValue(request.value("directory")), from, limit)
                : repository->ontology().queryFiles(query, from, limit);
            for (const auto &entry : page.files) {
                if (entry.path.starts_with(".originals/")) continue;
                const auto slash = entry.path.find('/'); if (slash == std::string::npos) continue;
                const auto key = qtext(entry.path.substr(0, slash));
                for (const auto section : m_drive.sections()) if (storeSectionKey(section) == key) {
                    const auto native = filePath(section, qtext(entry.path.substr(slash + 1)));
                    if (!native.isEmpty() && QFileInfo(native).isFile()) if (auto current = repository->lookup(entry.path)) files.append(row(*current));
                }
            }
            if (page.next) next = cursorJson(*page.next);
        } else {
            const auto section = utf8(request.value("section").toString("files"));
            std::optional<StoreSection> selectedSection;
            for (const auto candidate : m_drive.sections())
                if (utf8(storeSectionKey(candidate)) == section) { selectedSection = candidate; break; }
            if (!selectedSection) throw std::runtime_error("Unknown search section.");
            FileFilter filter; filter.text = utf8(request.value("text").toString()); filter.pathPrefix = utf8(request.value("pathPrefix").toString());
            filter.allKeywords = strings(request.value("keywords")); filter.collections = strings(request.value("collections"));
            if (request.contains("minimumRating")) { const auto rating = unsignedValue(request.value("minimumRating")); if (rating > 5) throw std::runtime_error("Rating must be 0 to 5."); filter.minimumRating = unsigned(rating); }
            if (request.contains("color")) {
                constexpr std::array<const char *, 8> colors{"none","red","orange","yellow","green","blue","purple","gray"};
                const auto wanted = stringValue(request.value("color")); const auto it = std::ranges::find(colors, wanted);
                if (it == colors.end()) throw std::runtime_error("Unknown file color."); filter.colors = {static_cast<ColorLabel>(it - colors.begin())};
            }
            const auto fields = request.value("fields").toObject(); for (auto it = fields.begin(); it != fields.end(); ++it) filter.fields.emplace(utf8(it.key()), stringValue(it.value()));
            const auto containerRoot=detail::nativePath(m_drive.rootPath());
            const auto indexPath=containerRoot/".iisacc-file-provider"/"metadata-paths.sqlite3";
            std::error_code indexError; const auto indexStatus=std::filesystem::symlink_status(indexPath,indexError);
            if (indexError && indexError!=std::errc::no_such_file_or_directory) throw std::runtime_error(indexError.message());
            const bool hasDirectoryIndex=std::filesystem::exists(indexStatus) || std::filesystem::is_symlink(indexStatus);
            auto fingerprintRequest=request; fingerprintRequest.remove("cursor");
            const auto fingerprint=QString::fromLatin1(QCryptographicHash::hash(
                QJsonDocument(fingerprintRequest).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex());
            const bool composite=cursor.value("kind").toString()=="directory-metadata-v1";
            if (composite && (!hasDirectoryIndex || cursor.value("fingerprint").toString()!=fingerprint))
                throw std::runtime_error("Search cursor belongs to another filter or missing index.");
            if (cursor.contains("kind") && !composite) throw std::runtime_error("Unknown search cursor.");
            const auto phase=composite?cursor.value("phase").toString():QStringLiteral("legacy");
            if (phase!="legacy" && phase!="directory") throw std::runtime_error("Invalid search cursor phase.");
            const auto legacyCursor=composite?cursor.value("legacy").toObject():cursor;
            std::optional<FileCursor> from;
            if (!legacyCursor.isEmpty()) from = FileCursor{stringValue(legacyCursor.value("catalog")), unsignedValue(legacyCursor.value("revision")),
                std::int64_t(unsignedValue(legacyCursor.value("afterIndex"))), stringValue(legacyCursor.value("filter"))};
            FilePage page;
            const auto sectionRoot=detail::nativePath(m_drive.sectionPath(*selectedSection));
            const auto catalogPath=sectionRoot/".iisacc-file-provider/catalog.sqlite3";
            std::error_code catalogError; const auto catalogStatus=std::filesystem::symlink_status(catalogPath,catalogError);
            if (catalogError && catalogError!=std::errc::no_such_file_or_directory) throw std::runtime_error(catalogError.message());
            const bool hasCatalog=std::filesystem::exists(catalogStatus) || std::filesystem::is_symlink(catalogStatus);
            if (phase=="legacy") {
                if (repository) page = repository->search(section, filter, from, limit);
                else if (hasCatalog) {
                    FileCatalog catalog(sectionRoot, FileCatalog::Access::ReadOnly);
                    page = catalog.search(filter, from, limit);
                    std::erase_if(page.files, [&](const auto &entry) {
                        try { return !catalog.matchesIdentity(entry.key, entry.path); }
                        catch (...) { return true; }
                    });
                } else if (!hasDirectoryIndex) return {{"files", QJsonArray{}}, {"pending", true}};
            }
            for (const auto &entry : page.files) {
                const auto native = filePath(*selectedSection, qtext(entry.path));
                if (native.isEmpty() || !QFileInfo(native).isFile()) continue;
                const auto current = repository ? repository->lookup(section + '/' + entry.path) : std::nullopt;
                bool recordedIsCurrent = false;
                if (current) {
                    try { recordedIsCurrent = ObjectSource::inspect(detail::nativePath(native)).stamp == current->sourceStamp; }
                    catch (...) { continue; }
                }
                if (current && recordedIsCurrent) {
                    auto value = row(*current); value.insert("title", qtext(entry.title)); value.insert("rating", int(entry.rating)); files.append(value);
                } else {
                    bool sameRecordedResource = false;
                    if (current) {
                        try {
                            const auto matches = repository->ontology().queryFiles({FileRepository::fileClass, true,
                                {{"society:catalogKey", OntologyValue::text(entry.key)}}}, {}, 2);
                            sameRecordedResource = matches.files.size() == 1 && matches.files.front().key == current->key;
                        } catch (...) { /* Do not assign an unverified recorded identity. */ }
                    }
                    QJsonObject value{{"catalogKey", qtext(entry.key)}, {"resourceId", qtext(sameRecordedResource ? current->key : entry.key)},
                        {"path", qtext(section + '/' + entry.path)}, {"size", number(entry.size)},
                        {"title", qtext(entry.title)}, {"rating", int(entry.rating)}, {"resourceStatus", "working-copy-only"}};
                    if (sameRecordedResource) {
                        value.insert("objectKey", qtext(current->key));
                        value.insert("recordedRevisionStatus", "stale");
                    }
                    files.append(value);
                }
            }
            if (page.next) {
                next=hasDirectoryIndex?QJsonObject{{"kind","directory-metadata-v1"},{"fingerprint",fingerprint},
                    {"phase","legacy"},{"legacy",cursorJson(*page.next)}}:cursorJson(*page.next);
            } else if (hasDirectoryIndex) {
                // A search cursor is intentionally not a snapshot: callers
                // restart if the index changes during pagination.
                std::string after=composite && phase=="directory"?stringValue(cursor.value("after")):std::string{};
                DirectoryMetadataIndex index(containerRoot,DirectoryMetadataIndex::Access::ReadOnly);
                std::unique_ptr<FileCatalog> catalog;
                if (hasCatalog) catalog=std::make_unique<FileCatalog>(sectionRoot,FileCatalog::Access::ReadOnly,
                    FileRepository::classificationDirectory(containerRoot,section));
                const auto sectionBytes=sectionRoot.lexically_relative(containerRoot).generic_u8string();
                const std::string sectionAddress(reinterpret_cast<const char *>(sectionBytes.data()),sectionBytes.size());
                const auto prefix=sectionAddress+'/';
                constexpr std::string_view suffix=".iisacc.json";
                bool more=std::size_t(files.size())>=limit;
                std::size_t visited=0;
                while (!more && visited<1024) {
                    const auto paths=index.pathsPage(after,std::min<std::size_t>(128,1024-visited));
                    if (paths.paths.empty()) break;
                    for (std::size_t i=0;i<paths.paths.size();++i) {
                        const auto &address=paths.paths[i]; after=address; ++visited;
                        if (address.starts_with(prefix) && address.ends_with(suffix)) {
                            const auto asset=address.substr(0,address.size()-suffix.size());
                            const auto relative=asset.substr(prefix.size());
                            const auto bytes=index.read(asset);
                            if (!bytes) throw std::runtime_error("Indexed metadata disappeared during search.");
                            const auto document=QJsonDocument::fromJson(QByteArray::fromStdString(*bytes)).object();
                            if (document.value("nativeIdentity").toString().isEmpty())
                                throw std::runtime_error("The directory metadata owner is not verified.");
                            if (catalog && (catalog->lookupPath(relative) || catalog->lookupIdentity(relative)))
                                throw std::runtime_error("Multiple catalog owners require reconciliation.");
                            if (repository && repository->lookup(section+'/'+relative))
                                throw std::runtime_error("Multiple file owners require reconciliation.");
                            if (matchesDirectoryMetadata(qtext(relative),document,filter)) {
                                const auto state=index.inspectAsset(asset);
                                const auto metadata=document.value("metadata").toObject();
                                const auto key=document.value("fileKey").toString();
                                files.append(QJsonObject{{"catalogKey",key},{"resourceId",key},
                                    {"path",qtext(section+'/'+relative)},{"size",number(state.size)},
                                    {"title",metadata.value("title").toString()},{"rating",metadata.value("rating").toInt()},
                                    {"resourceStatus","directory-metadata-only"}});
                            }
                        }
                        if (std::size_t(files.size())>=limit || visited>=1024) {
                            more=(i+1<paths.paths.size()) || bool(paths.next); break;
                        }
                    }
                    if (more || visited>=1024 || !paths.next) break;
                }
                if (more) next={{"kind","directory-metadata-v1"},{"fingerprint",fingerprint},
                    {"phase","directory"},{"after",qtext(after)}};
            }
        }
        if (error) error->clear(); return {{"files", files}, {"next", next}, {"provider", "iiFileProvider"}};
    } catch (const std::exception &e) { if (error) *error = QString::fromUtf8(e.what()); return {}; }
}
}
