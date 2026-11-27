#include <FileRepository.h>
#include <iiFileProviderNative.h>
#include <iiFileProviderPresentation.h>
#include <filesystem>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;
using namespace iiSocietyContainer;
namespace native = iiFileProvider::native;

int main(int argc, char **argv) try {
    if (argc != 2) throw std::runtime_error("resource workspace required");
    const auto root = fs::absolute(argv[1]) / "installed.societycontainer";
    native::File::createDirectories(root / "Files");
    native::File::create(root / "Files" / "cover.txt", "installed resource");
    {
        FileRepository repository(root, "installed-consumer", {{"files", root / "Files"}});
        const auto file = repository.observe("files/cover.txt");
        auto resource = repository.resource(file.path);
        if (!resource || resource->id != file.key || resource->entitlementFileStatus != "ready")
            throw std::runtime_error("installed package did not create the resource");
        repository.setEntitlement(file.path, R"({"schemaVersion":1,"grants":[]})");
        repository.setResourceAttribute(file.path, "project", "example");
        repository.setReplica(file.path, {"remote", resource->contentRevision, "device:cover"});
        resource = repository.resource(file.path);
        if (!resource || resource->replicas.size() != 1 || resource->attributes.at("project") != "example" ||
            repository.findResourceAttribute("project", "example").files.size() != 1)
            throw std::runtime_error("installed resource API failed");
        iiFileProvider::FileMetadata metadata;
        metadata.title = "Installed verified";
        (void)repository.observe(file.path, metadata);
        iiFileProvider::FileFilter filter;
        filter.text = "verified";
        if (repository.search("files", filter).files.size() != 1)
            throw std::runtime_error("installed classification search failed");
        // Keep the original inode alive while another independent file takes
        // its path, as an atomic editor save would do.
        const auto path = root / "Files" / "cover.txt", held = root / "held-cover.txt";
        native::Presentation::cancelPending(path);
        fs::rename(path, held);
        native::File::create(path, "independent replacement");
        if (!repository.search("files", filter).files.empty() ||
            !repository.findResourceAttribute("project", "example").files.empty())
            throw std::runtime_error("installed search exposed the previous path occupant");
        fs::remove(path);
        fs::rename(held, path);
        if (repository.search("files", filter).files.size() != 1 ||
            repository.findResourceAttribute("project", "example").files.size() != 1)
            throw std::runtime_error("installed search did not recover the original occupant");
        repository.endSession();
    }
    native::Presentation::cancelPending(root);
    std::cout << "installed resource consumer passed\n";
    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
