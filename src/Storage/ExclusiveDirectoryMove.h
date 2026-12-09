#pragma once

#include <filesystem>
#include <system_error>

namespace iiSocietyContainer::detail {

/// Rename a directory on the same filesystem without replacing a destination.
/// Unsupported platforms report an error rather than falling back to a copy.
std::error_code moveDirectoryExclusive(const std::filesystem::path &source,
                                       const std::filesystem::path &destination) noexcept;

} // namespace iiSocietyContainer::detail
