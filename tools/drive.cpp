#include <iiFileProviderDevice.h>
#include <SocietyDrive.h>
#include <ModelStore.h>
#include <ApplicationStorage.h>
#include <ModelCache.h>
#include <FileRepository.h>
#include <LegacyMetadataArchive.h>

#include <QtCore/QCoreApplication>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>

using namespace iiSocietyContainer;

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    const auto args = app.arguments();
    iiFileProvider::FileDevice output;
    output.open(stdout, QIODevice::WriteOnly);
    if (args.size()==7 && args[1]=="provider-project-metadata" && args[6]=="--offline") {
        try {
            const auto source=std::filesystem::path(args[2].toStdU16String());
            const auto destination=std::filesystem::path(args[3].toStdU16String());
            const auto result=iiFileProvider::LegacyMetadataArchive::create(
                source,destination,args[4].toUtf8().toStdString(),args[5].toUtf8().toStdString());
            output.write(QJsonDocument(QJsonObject{{"created",true},{"tables",QString::number(result.tables)},
                {"rows",QString::number(result.rows)},{"chunks",QString::number(result.chunks)}}).toJson());
            return 0;
        } catch(const std::exception &failure) {
            output.write(QJsonDocument(QJsonObject{{"error",QString::fromUtf8(failure.what())}}).toJson());
            return 1;
        }
    }
    if (args.size() == 5 && args[1] == "provider-migrate" && args[4] == "--offline") {
        QString error;
        const auto drive=SocietyDrive::inspect(args[2],&error);
        if (!drive || !drive->isReady()) {
            output.write(QJsonDocument(QJsonObject{{"error",error.isEmpty()?QStringLiteral("The Society drive is unavailable."):error}}).toJson());
            return 1;
        }
        try {
            const auto root=std::filesystem::path(drive->rootPath().toStdU16String());
            const auto legacy=root/".society-file-provider"/std::filesystem::path(args[3].toStdU16String());
            FileRepository::migrateLegacyPackage(root,legacy,drive->storageIdentifier().toStdString());
            output.write(QJsonDocument(QJsonObject{{"migrated",true},
                {"path",QString::fromStdU16String(FileRepository::packagePath(root).u16string())}}).toJson());
            return 0;
        } catch(const std::exception &failure) {
            output.write(QJsonDocument(QJsonObject{{"error",QString::fromUtf8(failure.what())}}).toJson());
            return 1;
        }
    }
    if ((args.size() == 5 && (args[1] == "model-cache-primary" || args[1] == "model-cache-catalog")) ||
        (args.size() == 8 && args[1] == "model-cache-select")) {
        QString error;
        const auto storage = SharedStorage::open(args[2], &error);
        if (!storage || !storage->drive().isReady()) {
            output.write(QJsonDocument(QJsonObject{{"error", error.isEmpty() ? QStringLiteral("The Society drive is unavailable.") : error}}).toJson()); return 1;
        }
        const auto drive = storage->drive();
        ModelCache cache(std::filesystem::path(drive.rootPath().toStdU16String()), drive.identifier().toStdString(),
            args[3].toStdString(), std::filesystem::path(args[4].toStdU16String()), [drive] { return drive.isReady(); });
        QJsonObject result;
        std::string failure;
        if (args[1] == "model-cache-select") {
            const auto status = cache.select({args[5].toStdString(), args[6].toStdString(), args[7].toStdString()});
            if (!status) failure = status.error(); else result.insert("selected", true);
        } else if (args[1] == "model-cache-catalog") {
            const auto path = cache.catalog();
            if (!path) failure = path.error(); else result.insert("path", QString::fromStdU16String(path->u16string()));
        } else {
            const auto primary = cache.primary();
            if (!primary) failure = primary.error();
            else if (*primary) result.insert("primary", QJsonObject{{"resource", QString::fromStdString((*primary)->resource)},
                {"revision", QString::fromStdString((*primary)->revision)}, {"entry", QString::fromStdString((*primary)->entry)}});
            else result.insert("primary", QJsonValue::Null);
        }
        if (!failure.empty()) { result.insert("error", QString::fromStdString(failure)); output.write(QJsonDocument(result).toJson()); return 1; }
        output.write(QJsonDocument(result).toJson()); return 0;
    }
    if ((args.size() == 4 && (args[1] == "application" || args[1] == "logical")) || (args.size() == 3 && args[1] == "adopt-application")) {
        QString error; std::optional<SocietyDrive> drive;
        if (args[1] == "logical") drive = SocietyDrive::createLogical(args[2], args[3], &error);
        else {
            const auto storage = args[1] == "application" ? ApplicationStorage::openInGroup(args[2], args[3], &error)
                : ApplicationStorage::adoptInGroup(args[2], &error);
            if (storage) drive = storage->drive();
        }
        if (!drive) { output.write(QJsonDocument(QJsonObject{{"error", error}}).toJson()); return 1; }
        output.write(QJsonDocument(QJsonObject{{"identifier", drive->identifier()}, {"storageId", drive->storageIdentifier()},
            {"rootPath", drive->rootPath()}, {"ownerApplication", drive->ownerApplication()}}).toJson()); return 0;
    }
    if (args.size() == 2 && args[1] == QStringLiteral("catalog")) {
        QJsonArray sections;
        for (const auto section : allStoreSections()) {
            sections.append(QJsonObject{{"id", storeSectionKey(section)},
                {"name", storeSectionName(section)}, {"path", storeSectionName(section)}});
        }
        output.write(QJsonDocument(sections).toJson());
        return 0;
    }
    if (args.size() == 2 && args[1] == "model-types") {
        QJsonArray types;
        for (const auto type : allModelTypes()) types.append(modelTypeName(type));
        output.write(QJsonDocument(types).toJson()); return 0;
    }
    if (args.size() == 3 && (args[1] == "models" || args[1] == "organize-models" || args[1] == "repair-model-companions")) {
        QString error;
        const auto store = ModelStore::open(args[2], &error);
        if (!store) { output.write(QJsonDocument(QJsonObject{{"error", error}}).toJson()); return 1; }
        if (args[1] == "repair-model-companions") {
            QStringList errors; const auto repaired = store->repairCompanions(&errors);
            output.write(QJsonDocument(QJsonObject{{"repaired", QJsonArray::fromStringList(repaired)}, {"errors", QJsonArray::fromStringList(errors)}}).toJson());
            return errors.isEmpty() ? 0 : 1;
        }
        if (args[1] == "organize-models") {
            const auto report = store->organize();
            QJsonArray moved;
            for (const auto &move : report.moved) moved.append(QJsonObject{{"from", move.previousPath}, {"path", move.path}, {"type", modelTypeName(move.type)}});
            output.write(QJsonDocument(QJsonObject{{"moved", moved}, {"errors", QJsonArray::fromStringList(report.errors)}}).toJson());
            return report.errors.isEmpty() ? 0 : 1;
        }
        QJsonArray models;
        for (const auto &model : store->entries(&error)) models.append(QJsonObject{{"path", model.path}, {"relativePath", model.relativePath},
            {"type", modelTypeName(model.classification.type)}, {"recognized", model.classification.recognized}, {"evidence", model.classification.evidence}});
        output.write(QJsonDocument(QJsonObject{{"models", models}, {"error", error}}).toJson()); return error.isEmpty() ? 0 : 1;
    }
    if (args.size() != 3 || (args[1] != "create" && args[1] != "open")) {
        output.write("Usage: iiSocietyContainerDriveTool catalog | model-types | create <existing-absolute-parent-or-package> | open <existing-storage> | logical <path> <application> | application <shared-group> <application> | adopt-application <shared-group> | models <directory> | organize-models <directory> | repair-model-companions <directory> | provider-migrate <storage> <legacy-directory-name> --offline | provider-project-metadata <source-database> <new-database> <container-id> <source-label> --offline | model-cache-primary <storage> <app> <catalog> | model-cache-catalog <storage> <app> <catalog> | model-cache-select <storage> <app> <catalog> <resource> <revision> <entry>\n");
        return 2;
    }
    QString error;
    const auto drive = args[1] == "create" ? SocietyDrive::createAt(args[2], &error)
                                          : SocietyDrive::open(args[2], &error);
    if (!drive) {
        output.write(QJsonDocument(QJsonObject{{"error", error}}).toJson());
        return 1;
    }
    output.write(QJsonDocument(QJsonObject{{"identifier", drive->identifier()},
        {"displayName", drive->displayName()}, {"rootPath", drive->rootPath()}}).toJson());
    return 0;
}
