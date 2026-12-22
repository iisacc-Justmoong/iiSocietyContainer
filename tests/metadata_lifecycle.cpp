#include "FileOperations.h"
#include "FileRepository.h"
#include "LegacyObjectFixture.h"
#include "SharedStorage.h"
#include <DirectoryMetadataIndex.h>
#include <FileCatalog.h>
#include <ObjectSource.h>
#include <iiFileProviderPresentation.h>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <sqlite3.h>

namespace fs = std::filesystem;
using namespace iiSocietyContainer;
using iiFileProvider::DirectoryMetadataIndex;

/// Fail a lifecycle assertion with the condition that was violated.
static void require(bool condition, const std::string &message) {
    if (!condition) throw std::runtime_error(message);
}

/// Create a small native asset without constructing an object-store payload.
static void createAsset(const QString &path, const QByteArray &bytes) {
    QFile file(path);
    require(file.open(QIODevice::WriteOnly | QIODevice::NewOnly), "create asset");
    require(file.write(bytes) == bytes.size(), "write asset");
}

/// Detect an external deletion and a native rename without creating an object
/// payload store. Independent assets and their metadata remain unchanged.
static void externalMetadataReconciliation() {
    QTemporaryDir fixture(QDir::currentPath()+"/metadata-external-XXXXXX.societycontainer");
    require(fixture.isValid(),"create external deletion fixture");
    const auto drive=SocietyDrive::create(fixture.path());require(bool(drive),"create external deletion drive");
    const auto storage=SharedStorage::open(fixture.path());require(bool(storage),"open external deletion drive");
    createAsset(fixture.filePath("Files/removed.txt"),"removed original");
    createAsset(fixture.filePath("Files/moved.txt"),"moved original");
    createAsset(fixture.filePath("Files/retained.txt"),"retained original");
    QString error;
    for(const auto *name:{"removed.txt","moved.txt","retained.txt"})
        require(storage->recordFile(StoreSection::Files,QString::fromUtf8(name),&error),error.toStdString());
    const auto root=fs::path(fixture.path().toStdU16String());
    DirectoryMetadataIndex index(root,DirectoryMetadataIndex::Access::ReadOnly);
    const auto retained=index.read("Files/retained.txt");
    require(QFile::remove(fixture.filePath("Files/removed.txt")),"remove external asset");
    require(QFile::rename(fixture.filePath("Files/moved.txt"),fixture.filePath("Files/renamed.txt")),"rename external asset");
    require(storage->reconcileFiles(&error),error.toStdString());
    require(!index.contains("Files/removed.txt") && !QFileInfo::exists(fixture.filePath("Files/removed.txt.iisacc.json")),
            "external deletion retained metadata");
    require(!index.contains("Files/moved.txt") && index.contains("Files/renamed.txt") &&
            index.history("Files/renamed.txt").size()==2,"external rename lost its metadata history");
    require(index.read("Files/retained.txt")==retained && QFileInfo::exists(fixture.filePath("Files/retained.txt")),
            "external reconciliation changed an unrelated asset");
    require(!fs::exists(FileRepository::packagePath(root)/"objects.sqlite3"),
            "external reconciliation captured a native payload");
}

/// An old provider must be migrated offline before new ownership is assigned.
static void unmigratedHistoryIsNotForked() {
    QTemporaryDir fixture(QDir::currentPath()+"/metadata-unmigrated-XXXXXX.societycontainer");
    require(fixture.isValid(),"create unmigrated fixture");
    const auto drive=SocietyDrive::create(fixture.path()); require(bool(drive),"create unmigrated drive");
    const auto storage=SharedStorage::open(fixture.path()); require(bool(storage),"open unmigrated drive");
    createAsset(fixture.filePath("Files/source.txt"),"legacy source");
    const auto root=fs::path(fixture.path().toStdU16String());
    const auto legacy=root/".society-file-provider"/std::string(64,'a');
    fs::create_directories(legacy);
    { iiFileProvider::ObjectStore store(legacy,drive->storageIdentifier().toStdString(),iiFileProvider::ObjectStore::Access::Create); }
    QString error;
    require(!storage->recordFile(StoreSection::Files,"source.txt",&error) && !error.isEmpty(),
            "unmigrated history allowed a second file owner");
    require(!storage->reconcileFiles(&error) && !error.isEmpty(),"unmigrated history was silently reconciled");
    const auto trash=FileOperations(*drive).perform(FileOperations::Action::Trash,fixture.filePath("Files/source.txt"));
    require(!trash && QFileInfo::exists(fixture.filePath("Files/source.txt")),"unmigrated history allowed an unsafe trash move");
    require(!fs::exists(root/".iisacc-file-provider/metadata-paths.sqlite3") &&
            !QFileInfo::exists(fixture.filePath("Files/source.txt.iisacc.json")),
            "unmigrated history created a new metadata index");
}

/// Browse legacy and directory-owned metadata in bounded pages without
/// capturing the original files or losing a result at the storage boundary.
static void mixedMetadataSearch() {
    QTemporaryDir fixture(QDir::currentPath()+"/metadata-search-XXXXXX.societycontainer");
    require(fixture.isValid(),"create search fixture");
    const auto drive=SocietyDrive::create(fixture.path()); require(bool(drive),"create search drive");
    const auto storage=SharedStorage::open(fixture.path()); require(bool(storage),"open search drive");
    for (const auto name:{"legacy-alpha.txt","modern-alpha.txt","modern-beta.txt"})
        createAsset(fixture.filePath(QStringLiteral("Files/")+name),"no indexed body");
    const auto root=fs::path(fixture.path().toStdU16String());
    {
        iiFileProvider::FileCatalog catalog(root/"Files",iiFileProvider::FileCatalog::Access::Create,
            FileRepository::classificationDirectory(root,"files"));
        require(catalog.registerFile("legacy-alpha.txt").metadataWritten,"register legacy fixture");
    }
    QString error;
    require(storage->recordFile(StoreSection::Files,"modern-alpha.txt",&error),error.toStdString());
    require(storage->recordFile(StoreSection::Files,"modern-beta.txt",&error),error.toStdString());
    QJsonObject request{{"section","files"},{"text","alpha"},{"limit",1}};
    QStringList paths;
    for (int page=0;page<8;++page) {
        const auto result=storage->searchFiles(request,&error);
        require(error.isEmpty(),error.toStdString());
        for (const auto &item:result.value("files").toArray()) paths.append(item.toObject().value("path").toString());
        const auto next=result.value("next").toObject();
        if (next.isEmpty()) break;
        request.insert("cursor",next);
        require(page<7,"search cursor did not finish");
    }
    require(paths.size()==2 && paths.contains("files/legacy-alpha.txt") && paths.contains("files/modern-alpha.txt"),
            "mixed search lost or duplicated an owned file");
    require(!fs::exists(FileRepository::packagePath(root)/"objects.sqlite3"),"search captured file content");
}

/// A model's indexed preview is a second owned file in the same operation.
static void modelCompanionLifecycle() {
    QTemporaryDir fixture(QDir::currentPath()+"/metadata-companion-XXXXXX.societycontainer");
    require(fixture.isValid(),"create model fixture");
    const auto drive=SocietyDrive::create(fixture.path()); require(bool(drive),"create model drive");
    const auto storage=SharedStorage::open(fixture.path()); require(bool(storage),"open model drive");
    require(QDir().mkpath(fixture.filePath("Models/Other")),"create model category");
    const auto model=fixture.filePath("Models/Other/model.safetensors");
    const auto preview=fixture.filePath("Models/Other/model.preview.png");
    createAsset(model,"model"); createAsset(preview,"preview");
    QString error;
    require(storage->recordFile(StoreSection::Models,"Other/model.safetensors",&error),error.toStdString());
    require(storage->recordFile(StoreSection::Models,"Other/model.preview.png",&error),error.toStdString());
    DirectoryMetadataIndex index(fs::path(fixture.path().toStdU16String()),DirectoryMetadataIndex::Access::ReadOnly);
    FileOperations operations(*drive);
    const auto copied=operations.perform(FileOperations::Action::Duplicate,model);
    require(bool(copied),copied.error.toStdString());
    const auto copiedPreview=QFileInfo(copied.path).absolutePath()+"/model copy.preview.png";
    require(index.contains(drive->relativePath(copiedPreview).toStdString()),"model copy omitted companion metadata");
    const auto trashed=operations.perform(FileOperations::Action::Trash,model);
    require(bool(trashed),trashed.error.toStdString());
    const auto deletedPreview=QFileInfo(trashed.path).absolutePath()+"/model.preview.png";
    const auto deletedName=drive->relativePath(deletedPreview).toStdString();
    require(index.contains(deletedName) && !index.contains("Models/Other/model.preview.png"),"model trash omitted companion metadata");
    const auto restored=operations.perform(FileOperations::Action::Restore,trashed.path);
    require(bool(restored),restored.error.toStdString());
    require(index.contains("Models/Other/model.preview.png"),"model restore omitted the original companion metadata: "+restored.path.toStdString());
    require(!index.contains(deletedName),"model restore retained the deleted companion metadata");
    const auto again=operations.perform(FileOperations::Action::Trash,restored.path);
    require(bool(again),again.error.toStdString());
    const auto removed=operations.perform(FileOperations::Action::Remove,again.path);
    require(bool(removed),removed.error.toStdString());
    require(!index.contains(deletedName) && !QFileInfo::exists(deletedPreview),"model deletion left companion metadata");
    require(index.contains(drive->relativePath(copiedPreview).toStdString()),"model deletion damaged another copy");
}

/// Legacy classifications can exist without any archived object. Final
/// deletion must remove those catalog entries from every visited section.
static void catalogOnlyFinalDeletion() {
    QTemporaryDir fixture(QDir::currentPath()+"/catalog-final-XXXXXX.societycontainer");
    require(fixture.isValid(),"create catalog-only fixture");
    const auto drive=SocietyDrive::create(fixture.path()); require(bool(drive),"create catalog-only drive");
    const auto storage=SharedStorage::open(fixture.path()); require(bool(storage),"open catalog-only drive");
    const auto source=fixture.filePath("Files/catalog-only.txt");createAsset(source,"no history");
    const auto root=fs::path(fixture.path().toStdU16String());
    std::string key;
    {
        iiFileProvider::FileCatalog catalog(root/"Files",iiFileProvider::FileCatalog::Access::Create,
            FileRepository::classificationDirectory(root,"files"));
        const auto registered=catalog.registerFile("catalog-only.txt");
        require(registered.metadataWritten,"catalog-only registration");key=registered.file.key;
    }
    FileOperations operations(*drive);
    const auto trashed=operations.perform(FileOperations::Action::Trash,source);
    require(bool(trashed),trashed.error.toStdString());
    const auto deleted=operations.perform(FileOperations::Action::Remove,trashed.path);
    require(bool(deleted),deleted.error.toStdString());
    for (const auto section:{StoreSection::Files,StoreSection::Deleted}) {
        const auto sectionRoot=fs::path(drive->sectionPath(section).toStdU16String());
        if (!fs::exists(sectionRoot/".iisacc-file-provider/catalog.sqlite3")) continue;
        iiFileProvider::FileCatalog catalog(sectionRoot,iiFileProvider::FileCatalog::Access::ReadOnly);
        require(!catalog.lookup(key),"catalog-only final deletion retained a classification");
    }
    require(!fs::exists(FileRepository::packagePath(root)/"objects.sqlite3"),"catalog-only deletion created object history");
}

/// Final deletion removes only the selected legacy document and its metadata,
/// even if another document shares its stored content or an older tombstone exists.
static void legacyFinalDeletion() {
    QTemporaryDir fixture(QDir::currentPath()+"/legacy-final-XXXXXX.societycontainer");
    require(fixture.isValid(),"create legacy fixture");
    const auto drive=SocietyDrive::create(fixture.path()); require(bool(drive),"create legacy drive");
    const auto storage=SharedStorage::open(fixture.path()); require(bool(storage),"open legacy drive");
    const auto first=fixture.filePath("Files/first.txt"),second=fixture.filePath("Files/second.txt"),
               vanished=fixture.filePath("Files/vanished.txt");
    createAsset(first,"shared content");createAsset(second,"shared content");createAsset(vanished,"older history");
    std::string firstKey,firstRaw,secondKey,vanishedKey,classificationKey;
    fs::path entitlement;
    {
        const auto repository=storage->fileRepository();
        auto legacyWriter=legacyObjectFixtureWriter(*repository);
        auto &objects=*legacyWriter;
        const auto session=repository->sessionKey();
        const auto seed=[&](const QString &path,const char *logical) {
            const auto native=fs::path(path.toStdU16String());
            iiFileProvider::FileCatalog catalog(fs::path(fixture.filePath("Files").toStdU16String()),
                iiFileProvider::FileCatalog::Access::Create,
                FileRepository::classificationDirectory(fs::path(fixture.path().toStdU16String()),"files"));
            const auto classified=catalog.registerFile(QFileInfo(path).fileName().toStdString());
            require(classified.metadataWritten,"seed legacy classification");
            require(iiFileProvider::native::Presentation::waitForIdle(std::chrono::seconds(10)),"settle legacy fixture presentation");
            const auto captured=objects.importDocument(native,logical,{QFileInfo(path).fileName().toStdString()},session);
            (void)repository->observe(logical);
            return captured;
        };
        const auto a=seed(first,"files/first.txt"),b=seed(second,"files/second.txt"),c=seed(vanished,"files/vanished.txt");
        firstKey=a.file.key;firstRaw=a.original.record.key;secondKey=b.file.key;vanishedKey=c.file.key;
        const auto resource=repository->resource("files/first.txt");require(bool(resource),"legacy resource projection missing");
        entitlement=resource->entitlementFile;
        auto &ontology=repository->ontology();
        ontology.apply({iiFileProvider::OntologyProperty{"test:link","Link",iiFileProvider::OntologyValueKind::Resource,
                            FileRepository::fileClass,FileRepository::fileClass},
            iiFileProvider::OntologyDirectory{"Saved/Selected","Selected",{FileRepository::fileClass,true,
                {{"test:link",iiFileProvider::OntologyValue::resource(iiFileProvider::OntologyResource::file(firstKey))}}}}},
            ontology.revision(),session);
        iiFileProvider::FileCatalog catalog(fs::path(fixture.filePath("Files").toStdU16String()),
            iiFileProvider::FileCatalog::Access::ReadOnly);
        const auto classified=catalog.lookupPath("first.txt");require(bool(classified),"legacy classification missing");
        classificationKey=classified->key;
        (void)objects.erase(vanishedKey,c.file.version,session);
        require(QFile::remove(vanished),"remove older fixture source");
    }
    createAsset(fixture.filePath("Files/unselected-new.txt"),"new metadata only");
    QString reconcileError;
    require(storage->reconcileFiles(&reconcileError),reconcileError.toStdString());
    {
        iiFileProvider::FileCatalog catalog(fs::path(fixture.filePath("Files").toStdU16String()),
            iiFileProvider::FileCatalog::Access::ReadOnly);
        require(!catalog.lookupPath("unselected-new.txt"),"legacy reconciliation adopted a new file into its central catalog");
    }
    FileOperations operations(*drive);
    const auto trash=operations.perform(FileOperations::Action::Trash,first);
    require(bool(trash),trash.error.toStdString());
    const auto referenced=operations.perform(FileOperations::Action::Remove,trash.path);
    require(!referenced && QFileInfo::exists(trash.path),"a saved directory reference did not prevent final deletion");
    {
        const auto repository=storage->fileRepository(); auto &ontology=repository->ontology();
        ontology.apply({iiFileProvider::OntologyRemoveDirectory{"Saved/Selected"}},ontology.revision(),repository->sessionKey());
    }
    const auto entitlementName=QString::fromStdU16String(entitlement.u16string());
    QFile entitlementFile(entitlementName);
    require(entitlementFile.open(QIODevice::ReadOnly),"read entitlement fixture");
    const auto entitlementBefore=entitlementFile.readAll();entitlementFile.close();
    require(entitlementFile.open(QIODevice::WriteOnly|QIODevice::Truncate),"change entitlement fixture");
    require(entitlementFile.write("unexpected metadata")>0,"write conflicting entitlement");entitlementFile.close();
    const auto conflicting=operations.perform(FileOperations::Action::Remove,trash.path);
    require(!conflicting && QFileInfo::exists(trash.path),"conflicting metadata did not prevent deletion");
    require(entitlementFile.open(QIODevice::WriteOnly|QIODevice::Truncate),"restore entitlement fixture");
    require(entitlementFile.write(entitlementBefore)==entitlementBefore.size(),"restore entitlement bytes");entitlementFile.close();
    // An injected first history-write failure must leave the native item and
    // its private classification in Deleted so the operation can be retried.
    const auto dbPath=FileRepository::packagePath(fs::path(fixture.path().toStdU16String()))/"objects.sqlite3";
    sqlite3 *database=nullptr;
    require(sqlite3_open(dbPath.string().c_str(),&database)==SQLITE_OK,"open failure-injection database");
    require(sqlite3_exec(database,"CREATE TRIGGER deletion_failure BEFORE UPDATE OF deleted ON objects WHEN NEW.deleted=1 BEGIN SELECT RAISE(ABORT,'injected failure'); END",nullptr,nullptr,nullptr)==SQLITE_OK,
            "install failure-injection trigger");
    sqlite3_close(database);
    const auto failed=operations.perform(FileOperations::Action::Remove,trash.path);
    require(!failed && QFileInfo::exists(trash.path),"history failure destroyed the Deleted item");
    require(QDir(fixture.filePath("Deleted")).entryList({".society-removal-*"},QDir::AllEntries|QDir::Hidden|QDir::NoDotAndDotDot).isEmpty(),
            "history failure retained a staged duplicate");
    require(sqlite3_open(dbPath.string().c_str(),&database)==SQLITE_OK,"reopen failure-injection database");
    require(sqlite3_exec(database,"DROP TRIGGER deletion_failure",nullptr,nullptr,nullptr)==SQLITE_OK,"remove failure-injection trigger");
    sqlite3_close(database);
    const auto removed=operations.perform(FileOperations::Action::Remove,trash.path);
    require(bool(removed),removed.error.toStdString());
    require(QDir(fixture.filePath("Deleted")).entryList({".society-removal-*"},QDir::AllEntries|QDir::Hidden|QDir::NoDotAndDotDot).isEmpty(),
            "completed deletion retained a staged asset");
    const auto repository=storage->fileRepository({},FileRepository::Access::ReadOnly);
    require(!repository->objects().lookup(firstKey) && !repository->objects().lookup(firstRaw),
            "final deletion retained selected legacy payload history");
    require(repository->objects().lookup(secondKey).has_value() && repository->objects().validate(secondKey,1,true),
            "final deletion damaged another document sharing content");
    require(repository->objects().lookup(vanishedKey).has_value(),"final deletion removed an unrelated old tombstone");
    require(!fs::exists(entitlement),"final deletion retained a selected entitlement document");
    for (const auto section:{StoreSection::Files,StoreSection::Deleted}) {
        const auto path=fs::path(drive->sectionPath(section).toStdU16String());
        if (!fs::exists(path/".iisacc-file-provider/catalog.sqlite3")) continue;
        iiFileProvider::FileCatalog catalog(path,iiFileProvider::FileCatalog::Access::ReadOnly);
        require(!catalog.lookup(classificationKey),"final deletion retained selected catalog metadata");
    }
}

/// Verify recorded metadata follows a native asset through its whole lifetime.
int main(int argc, char **argv) try {
    QCoreApplication app(argc, argv);
    try { externalMetadataReconciliation(); } catch(const std::exception &e) { throw std::runtime_error(std::string("external reconciliation: ")+e.what()); }
    try { unmigratedHistoryIsNotForked(); } catch(const std::exception &e) { throw std::runtime_error(std::string("legacy migration: ")+e.what()); }
    try { mixedMetadataSearch(); } catch(const std::exception &e) { throw std::runtime_error(std::string("mixed search: ")+e.what()); }
    try { modelCompanionLifecycle(); } catch(const std::exception &e) { throw std::runtime_error(std::string("model companions: ")+e.what()); }
    try { catalogOnlyFinalDeletion(); } catch(const std::exception &e) { throw std::runtime_error(std::string("catalog final deletion: ")+e.what()); }
    QTemporaryDir fixture(QDir::currentPath() + "/metadata-lifecycle-XXXXXX.societycontainer");
    require(fixture.isValid(), "create isolated container");
    const auto drive = SocietyDrive::create(fixture.path());
    require(bool(drive), "create drive");
    const auto storage = SharedStorage::open(fixture.path());
    require(bool(storage), "open drive");
    const auto source = fixture.filePath("Files/selected.txt");
    createAsset(source, "selected payload");
    QString error;
    require(storage->reconcileFiles(&error),error.toStdString());
    require(!fs::exists(fs::path(fixture.path().toStdU16String())/".society-file-provider/objects.sqlite3") &&
            !fs::exists(FileRepository::packagePath(fs::path(fixture.path().toStdU16String()))/"objects.sqlite3") &&
            !QFileInfo::exists(fixture.filePath("Files/.iisacc-file-provider/catalog.sqlite3")),
            "background reconciliation created a legacy object or metadata database");
    require(storage->recordFile(StoreSection::Files, "selected.txt", &error), error.toStdString());
    const auto root = fs::path(fixture.path().toStdU16String());
    require(!fs::exists(FileRepository::packagePath(root) / "objects.sqlite3"),
            "recording created an object-store payload database");
    DirectoryMetadataIndex index(root, DirectoryMetadataIndex::Access::ReadOnly);
    require(index.contains("Files/selected.txt"), "recording did not publish directory metadata");
    const auto original = index.read("Files/selected.txt");
    require(bool(original), "recording metadata is missing");
    const auto originalId = QJsonDocument::fromJson(QByteArray::fromStdString(*original)).object().value("fileKey").toString();
    require(!originalId.isEmpty(), "metadata identity is missing");
    FileOperations operations(*drive);
    const auto renamed = operations.perform(FileOperations::Action::Rename, source, "renamed.txt");
    require(bool(renamed), renamed.error.toStdString());
    require(!index.contains("Files/selected.txt") && index.contains("Files/renamed.txt"), "rename did not move metadata index");
    const auto firstTrash = operations.perform(FileOperations::Action::Trash, renamed.path);
    require(bool(firstTrash), firstTrash.error.toStdString());
    const auto deleted = drive->relativePath(firstTrash.path).toStdString();
    require(index.contains(deleted) && !index.contains("Files/renamed.txt"), "trash did not move metadata index");
    const auto restored = operations.perform(FileOperations::Action::Restore, firstTrash.path);
    require(bool(restored), restored.error.toStdString());
    const auto restoredName = drive->relativePath(restored.path).toStdString();
    const auto restoredMetadata = index.read(restoredName);
    require(bool(restoredMetadata) && QJsonDocument::fromJson(QByteArray::fromStdString(*restoredMetadata)).object().value("fileKey").toString() == originalId,
            "restore changed the metadata owner");
    const auto duplicate = operations.perform(FileOperations::Action::Duplicate, restored.path);
    require(bool(duplicate), duplicate.error.toStdString());
    const auto duplicateName = drive->relativePath(duplicate.path).toStdString();
    const auto duplicateMetadata = index.read(duplicateName);
    require(bool(duplicateMetadata) && QJsonDocument::fromJson(QByteArray::fromStdString(*duplicateMetadata)).object().value("fileKey").toString() != originalId,
            "an explicit copy did not receive its own metadata identity");
    const auto secondTrash = operations.perform(FileOperations::Action::Trash, restored.path);
    require(bool(secondTrash), secondTrash.error.toStdString());
    const auto deletedAgain = drive->relativePath(secondTrash.path).toStdString();
    const auto removed = operations.perform(FileOperations::Action::Remove, secondTrash.path);
    require(bool(removed), removed.error.toStdString());
    require(!QFileInfo::exists(secondTrash.path) && !index.contains(deletedAgain), "permanent deletion left asset or indexed metadata");
    require(QFileInfo::exists(duplicate.path) && index.contains(duplicateName), "permanent deletion removed another asset");
    require(QDir().mkpath(fixture.filePath("Files/group/sub")), "create test directory");
    createAsset(fixture.filePath("Files/group/sub/member.txt"), "directory member");
    require(storage->recordFile(StoreSection::Files, "group/sub/member.txt", &error), error.toStdString());
    const auto directory = operations.perform(FileOperations::Action::Rename, fixture.filePath("Files/group"), "renamed-group");
    require(bool(directory), directory.error.toStdString());
    require(!index.contains("Files/group/sub/member.txt") && index.contains("Files/renamed-group/sub/member.txt"),
            "directory rename did not relocate descendant metadata");
    const auto groupTrash = operations.perform(FileOperations::Action::Trash, directory.path);
    require(bool(groupTrash), groupTrash.error.toStdString());
    const auto groupName = drive->relativePath(groupTrash.path).toStdString();
    require(index.contains(groupName + "/sub/member.txt"), "directory trash did not relocate descendant metadata");
    const auto groupRemoval = operations.perform(FileOperations::Action::Remove, groupTrash.path);
    require(bool(groupRemoval), groupRemoval.error.toStdString());
    require(!index.contains(groupName + "/sub/member.txt") && !QFileInfo::exists(groupTrash.path),
            "directory deletion left descendant metadata");
    require(!fs::exists(FileRepository::packagePath(root) / "objects.sqlite3"), "file operations captured a payload");
    require(storage->recordFileForUserJob(StoreSection::Files,QFileInfo(duplicate.path).fileName(),&error),error.toStdString());
    require(!fs::exists(FileRepository::packagePath(root) / "objects.sqlite3"), "user job captured a payload");
    createAsset(fixture.filePath("Files/unselected.txt"),"no capture");
    const auto repository=storage->fileRepository();
    bool rejected=false;
    try { (void)repository->observe(storage->managedFilePath(StoreSection::Files,"unselected.txt")); }
    catch (const std::exception &) { rejected=true; }
    require(rejected && repository->objects().count(true)==0,
            "legacy observe created a new payload history");
    rejected=false;
    try { (void)repository->objects().importDocument(root/"Files/unselected.txt","files/unselected.txt",
             {"unselected.txt"},repository->sessionKey()); }
    catch (const std::exception &) { rejected=true; }
    require(rejected && repository->objects().count(true)==0,
            "the public drive object view accepted a native payload");
    legacyFinalDeletion();
    std::cout << "Directory-owned metadata lifecycle uses no object payload store\n";
    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
