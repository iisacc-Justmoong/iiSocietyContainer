#pragma once

#include "FileRepository.h"
#include <memory>

/// Open a separate writer only to create historical payloads in disposable
/// fixtures. Product consumers receive a read-only repository object view.
inline std::unique_ptr<iiFileProvider::ObjectStore> legacyObjectFixtureWriter(
        iiSocietyContainer::FileRepository &repository) {
    auto &view=repository.objects();
    return std::make_unique<iiFileProvider::ObjectStore>(view.directory(),view.containerKey(),
        iiFileProvider::ObjectStore::Access::ReadWrite);
}
