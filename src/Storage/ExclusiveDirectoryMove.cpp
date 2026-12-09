#include "ExclusiveDirectoryMove.h"

#include <cerrno>
#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <stdio.h>
#elif defined(__linux__)
#include <fcntl.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace iiSocietyContainer::detail {

std::error_code moveDirectoryExclusive(const std::filesystem::path &source,
                                       const std::filesystem::path &destination) noexcept {
#if defined(_WIN32)
    if (::MoveFileW(source.c_str(),destination.c_str())) return {};
    return {static_cast<int>(::GetLastError()),std::system_category()};
#elif defined(__APPLE__)
    if (::renamex_np(source.c_str(),destination.c_str(),RENAME_EXCL)==0) return {};
    return {errno,std::generic_category()};
#elif defined(__linux__) && defined(SYS_renameat2)
    if (::syscall(SYS_renameat2,AT_FDCWD,source.c_str(),AT_FDCWD,destination.c_str(),1)==0) return {};
    return {errno,std::generic_category()};
#else
    (void)source; (void)destination;
    return std::make_error_code(std::errc::operation_not_supported);
#endif
}

} // namespace iiSocietyContainer::detail
