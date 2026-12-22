#include "LegacyClassificationMigration.h"
#include "ExclusiveRename.h"
#include "FileTreePaths.h"
#include <FileCatalog.h>
#include <DirectoryMetadataIndex.h>
#include <ObjectSource.h>
#include <TemporaryLease.h>
#include <SharedStorage.h>
#include <StorageMap.h>
#include <iiFileProviderDevice.h>
#include <iiFileProviderStorage.h>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUuid>
#include <memory>
#include <stdexcept>

namespace iiSocietyContainer::detail {
namespace {
void writeManifest(const QString &path, const QJsonObject &object) {
    iiFileProvider::SaveFile out(path); out.setDirectWriteFallback(false);
    const auto bytes = QJsonDocument(object).toJson(QJsonDocument::Compact);
    if (!out.open(QIODevice::WriteOnly) || out.write(bytes) != bytes.size() || !out.commit())
        throw std::runtime_error("Cannot save the classification recovery record.");
}
QString preserve(const SharedStorage &storage, const QString &source, const QString &logical,
                 const QString &reason, std::stop_token stop) {
    const QFileInfo before(source);
    if (!before.isFile() || before.isSymLink() || before.isJunction() || before.canonicalFilePath() != source)
        throw std::runtime_error("Legacy classification is unavailable or redirected.");
    if (before.size() > 4 * 1024 * 1024)
        throw std::runtime_error("Oversized legacy classification was left in place for manual recovery.");
    QString error;
    const auto vault = storage.ensureRuntimeDirectory("classifications/unresolved", &error);
    if (vault.isEmpty()) throw std::runtime_error(error.toStdString());
    const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const auto blob = QDir(vault).filePath(id + ".json");
    const auto manifest = QDir(vault).filePath(id + ".manifest.json");
    const auto held = before.absolutePath() + "/.iifile-quarantine-" + id;
    QJsonObject record{{"format", "iiSocietyContainer.UnresolvedClassification"}, {"schema", 1},
        {"original", logical}, {"claim", held}, {"blob", id + ".json"}, {"reason", reason}, {"state", "pending"}};
    writeManifest(manifest, record);
    if (!renameWithoutCopy(source, held)) throw std::runtime_error("Could not reserve the legacy classification.");
    try {
        const auto identity = iiFileProvider::ObjectSource::inspect(nativePath(held));
        QFile input(held); iiFileProvider::SaveFile output(blob); output.setDirectWriteFallback(false);
        if (!input.open(QIODevice::ReadOnly) || !output.open(QIODevice::WriteOnly))
            throw std::runtime_error("Could not open the classification recovery file.");
        QCryptographicHash hash(QCryptographicHash::Sha256); QByteArray buffer(1024 * 1024, Qt::Uninitialized);
        for (;;) {
            if (stop.stop_requested()) throw std::runtime_error("Classification migration cancelled.");
            const auto count = input.read(buffer.data(), buffer.size());
            if (count < 0) throw std::runtime_error("Could not read the legacy classification.");
            if (count == 0) break;
            hash.addData(QByteArrayView(buffer.constData(), count));
            if (output.write(buffer.constData(), count) != count)
                throw std::runtime_error("Could not preserve the legacy classification.");
        }
        input.close();
        if (iiFileProvider::ObjectSource::inspect(nativePath(held)) != identity)
            throw std::runtime_error("The legacy classification changed during migration.");
        if (!output.commit()) throw std::runtime_error("Could not publish the preserved classification.");
        if (iiFileProvider::ObjectSource::inspect(nativePath(held)) != identity)
            throw std::runtime_error("The legacy classification changed during publication.");
        if (!QFile::remove(held)) throw std::runtime_error("Could not remove the preserved legacy entry.");
        record.insert("sha256", QString::fromLatin1(hash.result().toHex()));
        record.insert("state", "preserved");
        writeManifest(manifest, record);
    } catch (...) {
        // An independently-created old name is never overwritten. In that case
        // the claim remains beside it and the pending record retains the address.
        if (QFileInfo::exists(held)) (void)renameWithoutCopy(held, source);
        throw;
    }
    return manifest;
}
}

QStringList isolateLegacyClassifications(const SocietyDrive &drive, std::stop_token stop, bool quarantineDetached) {
    QStringList warnings;
    if (!StorageMap(drive).isLocalAuthority()) return warnings;
    QString error; const auto storage = SharedStorage::open(drive.rootPath(), &error);
    if (!storage) throw std::runtime_error(error.toStdString());
    const auto containerRoot=nativePath(drive.rootPath());
    // A legacy classification catalog may exist without an object-history
    // store. Inspect and isolate those documents without creating an empty
    // payload-capable ObjectStore merely to obtain its background lease.
    const auto objectDatabase=FileRepository::packagePath(containerRoot)/"objects.sqlite3";
    const auto objectState=std::filesystem::symlink_status(objectDatabase);
    if(std::filesystem::is_symlink(objectState) ||
       (std::filesystem::exists(objectState) && !std::filesystem::is_regular_file(objectState)))
        throw std::runtime_error("The legacy object database is redirected.");
    std::unique_ptr<FileRepository> repository;
    if(std::filesystem::is_regular_file(objectState))
        repository=storage->fileRepository({}, FileRepository::Access::ReadWrite, FileRepository::Intent::Background);
    const auto metadataIndex=containerRoot/".iisacc-file-provider"/"metadata-paths.sqlite3";
    const auto metadataControl=containerRoot/".iisacc-file-provider";
    const auto metadataCoordination=metadataControl/"metadata-coordination";
    std::unique_ptr<iiFileProvider::DirectoryMetadataIndex> directoryOwner;
    const auto lockDirectory = QDir(drive.rootPath()).filePath(".society-sync");
    if (QFileInfo(lockDirectory).isSymLink() || !iiFileProvider::Directory().mkpath(lockDirectory))
        throw std::runtime_error("The Society operation directory is unavailable.");
    qsizetype seen = 0;
    for (const auto section : allStoreSections()) {
        const auto root = drive.sectionPath(section); const auto key = storeSectionKey(section);
        std::unique_ptr<iiFileProvider::FileCatalog> catalog;
        const auto sectionRoot=nativePath(root);
        const auto catalogDatabase=sectionRoot/".iisacc-file-provider"/"catalog.sqlite3";
        const auto privateRoot=FileRepository::classificationDirectory(containerRoot,key.toStdString());
        QStringList directories{root};
        while (!directories.isEmpty()) {
            if (stop.stop_requested()) throw std::runtime_error("Classification migration cancelled.");
            const QDir directory(directories.takeLast());
            for (const auto &entry : directory.entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, QDir::Name)) {
                if (stop.stop_requested()) throw std::runtime_error("Classification migration cancelled.");
                if (++seen > 250000) throw std::runtime_error("Classification migration exceeded the inventory limit.");
                if (entry.isSymLink() || entry.isJunction()) {
                    if (entry.fileName().endsWith(".iisacc.json", Qt::CaseInsensitive))
                        warnings.append(QStringLiteral("Redirected classification requires manual recovery: %1").arg(entry.absoluteFilePath()));
                    continue;
                }
                // Without an ObjectStore there is no repository scan to
                // catch stale private sidecars. Revalidate their catalog owner
                // and native identity, and report conflicts without deleting
                // or assigning either file's classification to another file.
                if (!repository && quarantineDetached &&
                    (entry.isFile() || (entry.isDir() && entry.suffix().compare("iiproject",Qt::CaseInsensitive)==0)) &&
                    !entry.fileName().endsWith(".iisacc.json",Qt::CaseInsensitive)) {
                    const auto sectionRelative=QDir(root).relativeFilePath(entry.absoluteFilePath());
                    auto privateDocument=privateRoot/nativePath(sectionRelative); privateDocument += ".iisacc.json";
                    std::error_code problem;const auto state=std::filesystem::symlink_status(privateDocument,problem);
                    if(problem && problem!=std::errc::no_such_file_or_directory)throw std::runtime_error(problem.message());
                    if(std::filesystem::exists(state) || std::filesystem::is_symlink(state)) {
                        try {
                            if(std::filesystem::is_symlink(state) || !std::filesystem::is_regular_file(state))
                                throw std::runtime_error("The private classification is redirected.");
                            const auto dbState=std::filesystem::symlink_status(catalogDatabase);
                            if(std::filesystem::is_symlink(dbState) || !std::filesystem::is_regular_file(dbState))
                                throw std::runtime_error("The private classification has no verified catalog.");
                            if(!catalog)catalog=std::make_unique<iiFileProvider::FileCatalog>(
                                sectionRoot,iiFileProvider::FileCatalog::Access::ReadWrite,privateRoot);
                            const auto owner=catalog->lookupPath(sectionRelative.toUtf8().toStdString());
                            if(!owner || !catalog->matchesIdentity(owner->key,sectionRelative.toUtf8().toStdString()) ||
                               iiFileProvider::FileCatalog::classificationOwnerAt(nativePath(entry.absoluteFilePath()),privateDocument)!=owner->key)
                                throw std::runtime_error("The private classification owner is not the current file.");
                        } catch(const std::exception &failure) {
                            warnings.append(QStringLiteral("Private classification requires recovery: %1: %2")
                                .arg(sectionRelative,QString::fromUtf8(failure.what())));
                        }
                    }
                }
                if (entry.isDir()) {
                    if (!entry.fileName().startsWith('.') && entry.suffix().compare("iiproject", Qt::CaseInsensitive) != 0
                        && entry.canonicalFilePath() == entry.absoluteFilePath()) directories.append(entry.absoluteFilePath());
                    continue;
                }
                if (!entry.isFile() || !entry.fileName().endsWith(".iisacc.json", Qt::CaseInsensitive)) continue;
                const auto source = entry.absoluteFilePath();
                const auto asset = source.chopped(int(QStringLiteral(".iisacc.json").size()));
                if (!directoryOwner) {
                    std::error_code problem;const auto status=std::filesystem::symlink_status(metadataIndex,problem);
                    if (problem && problem!=std::errc::no_such_file_or_directory) throw std::runtime_error(problem.message());
                    if (std::filesystem::exists(status) || std::filesystem::is_symlink(status))
                        directoryOwner=std::make_unique<iiFileProvider::DirectoryMetadataIndex>(
                            containerRoot,iiFileProvider::DirectoryMetadataIndex::Access::ReadOnly);
                }
                if (directoryOwner && directoryOwner->contains(QDir(drive.rootPath()).relativeFilePath(asset).toUtf8().toStdString()))
                    continue;
                // The ordinary intake can first rebind an externally moved
                // file by its verified native identity. Do not quarantine its
                // old document before that identity reconciliation runs.
                if (!quarantineDetached && !QFileInfo::exists(asset)) continue;
                const auto relative = QDir(root).relativeFilePath(asset);
                const auto logical = key + '/' + QDir(root).relativeFilePath(source);
                bool complete = false;
                while (!complete && !stop.stop_requested()) {
                    iiFileProvider::LockFile operation(QDir(lockDirectory).filePath("operation.lock"));
                    operation.setStaleLockTime(0);
                    QElapsedTimer timer; timer.start();
                    while (!stop.stop_requested() && !operation.tryLock(50))
                        if (timer.elapsed() > 5000) throw std::runtime_error("A file operation is preventing classification migration.");
                    if (stop.stop_requested()) throw std::runtime_error("Classification migration cancelled.");
                    const auto migrate=[&](std::stop_token token) {
                        if (token.stop_requested() || !QFileInfo::exists(source)) return;
                        // Take the same cross-process lease as the directory
                        // metadata owner before deciding that a sidecar is
                        // legacy. Otherwise a simultaneous publish could be
                        // mistaken for an unindexed classification.
                        for(const auto &directory:{metadataControl,metadataCoordination}) {
                            std::error_code stateError;const auto state=std::filesystem::symlink_status(directory,stateError);
                            if(stateError && stateError!=std::errc::no_such_file_or_directory)
                                throw std::runtime_error(stateError.message());
                            if(!std::filesystem::exists(state) && !std::filesystem::is_symlink(state)) {
                                (void)iiFileProvider::native::createDirectory(directory,stateError);
                                if(stateError)throw std::runtime_error(stateError.message());
                            }
                            if(std::filesystem::is_symlink(std::filesystem::symlink_status(directory)) ||
                               !std::filesystem::is_directory(directory) || std::filesystem::canonical(directory)!=directory)
                                throw std::runtime_error("The metadata coordination directory is redirected.");
                        }
                        iiFileProvider::TemporaryLease metadataLease(metadataCoordination,iiFileProvider::TemporaryLease::Mode::TryExclusive);
                        if(!metadataLease.locked())throw std::runtime_error("A metadata writer is preventing classification migration.");
                        const auto indexState=std::filesystem::symlink_status(metadataIndex);
                        if(std::filesystem::is_symlink(indexState) ||
                           (std::filesystem::exists(indexState) && !std::filesystem::is_regular_file(indexState)))
                            throw std::runtime_error("The metadata index is redirected.");
                        if(std::filesystem::is_regular_file(indexState)) {
                            if(!directoryOwner)directoryOwner=std::make_unique<iiFileProvider::DirectoryMetadataIndex>(
                                containerRoot,iiFileProvider::DirectoryMetadataIndex::Access::ReadOnly);
                            const auto name=QDir(drive.rootPath()).relativeFilePath(asset).toUtf8().toStdString();
                            if(directoryOwner->contains(name))return;
                            // macOS may enumerate a canonically equivalent
                            // Unicode spelling different from the indexed
                            // spelling. Compare native files, not just bytes.
                            const auto candidate=QDir(drive.rootPath()).relativeFilePath(source).normalized(QString::NormalizationForm_C).toCaseFolded();
                            for(const auto &address:directoryOwner->paths()) {
                                const auto indexed=QString::fromUtf8(address.data(),qsizetype(address.size()));
                                if(indexed.normalized(QString::NormalizationForm_C).toCaseFolded()!=candidate)continue;
                                std::error_code comparisonError;
                                if(std::filesystem::equivalent(containerRoot/nativePath(indexed),nativePath(source),comparisonError) && !comparisonError)
                                    return;
                                throw std::runtime_error("A metadata address aliases the legacy classification; recovery is required.");
                            }
                        }
                        QString problem;
                        try {
                            if (!catalog) {
                                if(!repository) {
                                    const auto state=std::filesystem::symlink_status(catalogDatabase);
                                    if(std::filesystem::is_symlink(state) || !std::filesystem::is_regular_file(state))
                                        throw std::runtime_error("The classification has no verified catalog.");
                                }
                                catalog = std::make_unique<iiFileProvider::FileCatalog>(sectionRoot,
                                    repository ? iiFileProvider::FileCatalog::Access::Create : iiFileProvider::FileCatalog::Access::ReadWrite,
                                    privateRoot);
                            }
                            const QFileInfo target(asset);
                            if (target.isSymLink() || target.isJunction() || target.canonicalFilePath() != asset)
                                throw std::runtime_error("The associated asset cannot be identified safely.");
                            // The pathname alone cannot establish that this is still
                            // the registered object after an external replacement.
                            const auto old = catalog->lookupPath(relative.toUtf8().toStdString());
                            if (!old) throw std::runtime_error("The classification owner has no verified catalog identity.");
                            if (target.isFile()) (void)catalog->read(old->key, 0, 1);
                            else if (target.isDir()) (void)catalog->resolvePackage(old->key);
                            iiFileProvider::MetadataWrite result;
                            if (target.isFile()) result = catalog->registerFile(relative.toUtf8().toStdString());
                            else if (target.isDir() && target.suffix().compare("iiproject", Qt::CaseInsensitive) == 0)
                                result = catalog->registerPackage(relative.toUtf8().toStdString());
                            else throw std::runtime_error("The associated asset is missing or unsupported.");
                            if (!result.metadataWritten) throw std::runtime_error(result.metadataError);
                            if (QFileInfo::exists(source)) throw std::runtime_error("The legacy classification is still present.");
                            return;
                        } catch (const std::exception &failure) { problem = QString::fromUtf8(failure.what()); }
                        if (token.stop_requested()) return;
                        try {
                            (void)preserve(*storage, source, logical, problem, token);
                        } catch (const std::exception &failure) {
                            if (token.stop_requested()) throw;
                            warnings.append(QStringLiteral("Could not isolate %1; recovery is required: %2")
                                .arg(logical, QString::fromUtf8(failure.what())));
                        }
                    };
                    if(repository) complete=repository->tryBackgroundOperation(migrate,stop);
                    else {migrate(stop);complete=!stop.stop_requested();}
                }
            }
        }
    }
    // Unresolved items remain visible to the job/notification consumer on
    // every later reconciliation until an explicit recovery removes the
    // record. Successful isolation is not a successful identity match.
    if (!quarantineDetached) return warnings;
    QString vaultError;
    const auto vaultPath = storage->runtimePath("classifications/unresolved", &vaultError);
    if (vaultPath.isEmpty()) throw std::runtime_error(vaultError.toStdString());
    const QDir vault(vaultPath);
    for (const auto &entry : vault.entryInfoList({"*.manifest.json"}, QDir::Files | QDir::NoSymLinks, QDir::Name)) {
        QFile file(entry.absoluteFilePath());
        if (entry.size() > 65536 || !file.open(QIODevice::ReadOnly)) {
            warnings.append(QStringLiteral("An unresolved classification record cannot be read: %1").arg(entry.absoluteFilePath()));
            continue;
        }
        const auto document = QJsonDocument::fromJson(file.readAll()).object();
        if (document.value("format").toString() != "iiSocietyContainer.UnresolvedClassification"
            || document.value("schema").toInt() != 1 || document.value("original").toString().isEmpty()) {
            warnings.append(QStringLiteral("An unresolved classification record is invalid: %1").arg(entry.absoluteFilePath()));
            continue;
        }
        const auto blobName = document.value("blob").toString();
        const QFileInfo blob(vault.filePath(blobName));
        const bool preserved = document.value("state").toString() == "preserved"
            && !blobName.isEmpty() && QFileInfo(blobName).fileName() == blobName
            && blob.isFile() && !blob.isSymLink() && !blob.isJunction();
        warnings.append((preserved
            ? QStringLiteral("Unresolved classification %1 is preserved at %2: %3")
            : QStringLiteral("Unresolved classification %1 requires recovery from %2: %3"))
            .arg(document.value("original").toString(), entry.absoluteFilePath(), document.value("reason").toString()));
    }
    return warnings;
}
}
