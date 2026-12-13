#include "DirectoryStorage.h"
#include "native_symlink.h"
#include <fstream>
#include <iostream>
#include <chrono>

int main(int argc, char** argv)
{
    namespace fs = std::filesystem;
    using iiSocietyContainer::DirectoryStorage;
    if (argc != 2) return 1;
    const auto root = fs::canonical(argv[1]) / ("directory-storage-native-fixture-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    if (fs::exists(root)) return 2;
    fs::create_directory(root);
    struct Cleanup { fs::path path; ~Cleanup() { std::error_code error; fs::remove_all(path, error); } } cleanup{root};
    const auto check = [](bool valid, const char* message = "Directory storage assertion failed") {
        if (!valid) throw std::runtime_error(message);
    };
    try {
        check(!DirectoryStorage::prepare("relative"));
        auto result = DirectoryStorage::prepare(root);
        check(result && result->created && result->path == root / "Society.societycontainer");
        check(!fs::exists(root / "Society") && !fs::exists(result->path / "bands"));
        check(DirectoryStorage::isPackageDirectory(result->path));
        check(!DirectoryStorage::isPackageDirectory(root));
#ifdef _WIN32
        auto alternateName = root.filename().wstring();
        alternateName[0] = L'D'; // Only the spelling differs on case-insensitive volumes.
        const auto alternateRoot = root.parent_path() / alternateName;
        std::error_code comparisonError;
        if (fs::equivalent(root, alternateRoot, comparisonError) && !comparisonError) {
            const auto alternatePackage = alternateRoot / "Society.societycontainer";
            check(DirectoryStorage::isPackageDirectory(alternatePackage), "Case-only parent alias rejected");
            check(DirectoryStorage::isPackageDirectory(alternateRoot / "sOCIETY.SOCIETYCONTAINER"),
                  "Case-only package alias rejected");
            const auto alternateOpen = DirectoryStorage::prepare(alternateRoot);
            check(alternateOpen && !alternateOpen->created && fs::equivalent(alternateOpen->path, result->path),
                  "Case-only parent alias did not reuse the existing package");
            fs::create_directory(root / "child");
            check(!DirectoryStorage::isPackageDirectory(alternateRoot / "child/../Society.societycontainer"),
                  "Case-only alias permitted a parent-directory traversal");
        }
        const auto unicodeParent = root / fs::path(L"사용자.📁");
        fs::create_directory(unicodeParent);
        const auto unicodePackage = DirectoryStorage::prepare(unicodeParent);
        check(unicodePackage && unicodePackage->created && DirectoryStorage::isPackageDirectory(unicodePackage->path),
              "Unicode parent extension prevented package creation");
#endif
        std::ofstream(result->path / ".society-drive.json") << "adapter manifest";
        auto reopened = DirectoryStorage::prepare(result->path);
        check(reopened && !reopened->created && reopened->path == result->path);
        fs::create_directory(result->path / "Files");
        check(!DirectoryStorage::prepare(result->path / "Files"));
        check(!fs::exists(result->path / "Files/Society.societycontainer"));
        fs::create_directory(root / "conflict");
        std::ofstream(root / "conflict/Society.societycontainer") << "preserve";
        check(!DirectoryStorage::prepare(root / "conflict"));
        fs::create_directory(root / "redirect");
        test_support::create_symlink(root / "conflict", root / "redirect/Society.societycontainer", true);
        check(!DirectoryStorage::prepare(root / "redirect"));
#ifdef _WIN32
        if (fs::equivalent(root, alternateRoot, comparisonError) && !comparisonError)
            check(!DirectoryStorage::isPackageDirectory(alternateRoot / "redirect/Society.societycontainer"),
                  "Case-only alias permitted a redirected package");
#endif
        test_support::remove_symlink(root / "redirect/Society.societycontainer", true);
        fs::create_directory(root / "legacy");
        fs::create_directory(root / "legacy/bands");
        std::ofstream(root / "legacy/Info.plist") << "disk";
        check(!DirectoryStorage::prepare(root / "legacy"));
        fs::create_directory(root / "Old.societycontainer");
        fs::create_directory(root / "Old.societycontainer/bands");
        std::ofstream(root / "Old.societycontainer/Info.plist") << "old image";
        check(!DirectoryStorage::isPackageDirectory(root / "Old.societycontainer"));
        check(!DirectoryStorage::prepare(root / "Old.societycontainer"));
        fs::create_directory(root / "Bare");
        std::ofstream(root / "Bare/.society-drive.json") << "existing bare source";
        check(!DirectoryStorage::prepare(root / "Bare"));
        check(!fs::exists(root / "Bare/Society.societycontainer"));
        fs::create_directory(result->path / "Nested.societycontainer");
        check(!DirectoryStorage::prepare(result->path / "Nested.societycontainer"));
        std::cout << "Native directory preparation passed\n";
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 3; }
    return 0;
}
