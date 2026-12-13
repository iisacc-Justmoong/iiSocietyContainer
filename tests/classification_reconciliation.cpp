#include <FileRepository.h>
#include <FileCatalog.h>
#include <iiFileProviderNative.h>
#include <iiFileProviderStorage.h>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

namespace fs = std::filesystem;
using namespace iiSocietyContainer;
using namespace iiFileProvider;

void check(bool condition, const char *message) {
    if (!condition) throw std::runtime_error(message);
}

template<class Function> void rejects(Function action) {
    try { action(); } catch (const std::exception &) { return; }
    throw std::runtime_error("Reconciliation accepted a conflicting classification");
}

void replaceFile(const fs::path &path, const std::string &bytes) {
    native::OutputFile output(path); output << bytes;
}

int main(int argc, char **argv) try {
    check(argc == 2, "A private test workspace is required");
    const auto root = fs::absolute(fs::path(argv[1]) / "classification-reconciliation");
    const auto files = root / "Files";
    native::createDirectories(files);
    const auto asset = files / "asset.txt";
    const auto sidecar = FileRepository::classificationDirectory(root, "files") / "asset.txt.iisacc.json";
    replaceFile(asset, "original payload");
    FileRepository repository(root, "fixture", {{"files", files}});
    {
        FileCatalog catalog(files, FileCatalog::Access::Create, FileRepository::classificationDirectory(root, "files"));
        FileMetadata metadata; metadata.title = "Verified title";
        check(catalog.registerFile("asset.txt", metadata).metadataWritten, "Cannot create fixture classification");
    }
    const auto original = native::File::read(sidecar);
    auto altered = original;
    const auto title = altered.find("Verified title");
    check(title != std::string::npos, "Fixture title is missing");
    altered.replace(title, std::string("Verified title").size(), "Unverified title");
    replaceFile(sidecar, altered);
    replaceFile(asset, "updated payload");
    rejects([&] { (void)repository.reconcile(); });
    check(native::File::read(sidecar) == altered && native::File::read(asset) == "updated payload",
          "Rejected reconciliation changed a file or classification");
    replaceFile(sidecar, original);
    (void)repository.reconcile();

    // A moved file retains its native identity; a replacement at its old path
    // must never inherit the abandoned private document.
    native::renameFile(asset, files / "moved.txt");
    {
        FileCatalog catalog(files, FileCatalog::Access::Create, FileRepository::classificationDirectory(root, "files"));
        check(catalog.registerFile("moved.txt").metadataWritten, "Cannot register the moved fixture");
    }
    const auto stale = native::File::read(sidecar);
    replaceFile(asset, "independent replacement");
    rejects([&] { (void)repository.reconcile(); });
    check(native::File::read(sidecar) == stale && native::File::read(asset) == "independent replacement" &&
          native::File::read(files / "moved.txt") == "updated payload",
          "Reused path reconciliation changed an occupant or its classification");

    const auto adjacentRoot = fs::absolute(fs::path(argv[1]) / "adjacent-reconciliation");
    const auto adjacentFiles = adjacentRoot / "Files";
    native::createDirectories(adjacentFiles);
    const auto adjacentAsset = adjacentFiles / "asset.txt";
    const auto adjacentSidecar = adjacentFiles / "asset.txt.iisacc.json";
    replaceFile(adjacentAsset, "adjacent original");
    FileRepository adjacentRepository(adjacentRoot, "adjacent-fixture", {{"files", adjacentFiles}});
    {
        FileCatalog catalog(adjacentFiles);
        FileMetadata metadata; metadata.title = "Verified title";
        check(catalog.registerFile("asset.txt", metadata).metadataWritten, "Cannot create adjacent fixture");
    }
    auto adjacentAltered = native::File::read(adjacentSidecar);
    const auto adjacentTitle = adjacentAltered.find("Verified title");
    check(adjacentTitle != std::string::npos, "Adjacent fixture title is missing");
    adjacentAltered.replace(adjacentTitle, std::string("Verified title").size(), "Unverified title");
    replaceFile(adjacentSidecar, adjacentAltered);
    replaceFile(adjacentAsset, "adjacent update");
    rejects([&] { (void)adjacentRepository.reconcile(); });
    check(native::File::read(adjacentSidecar) == adjacentAltered &&
          native::File::read(adjacentAsset) == "adjacent update",
          "Rejected adjacent classification was overwritten or moved");
    std::cout << "Native legacy classification conflicts are detected and preserved\n";
    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
