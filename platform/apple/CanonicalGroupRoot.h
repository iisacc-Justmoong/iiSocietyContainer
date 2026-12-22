#pragma once

#include <QString>

namespace iiSocietyContainer::detail {
// Canonicalize only an OS-provided App Group directory. Ancestor aliases may
// be introduced by the OS; the final item must be an existing real directory.
// No directory is created and an invalid or redirected final item returns an
// empty value. The caller owns the returned string and remains responsible for
// establishing the App Group entitlement before invoking this helper.
[[nodiscard]] QString canonicalGroupRoot(const QString &path);
}
