#include "CanonicalGroupRoot.h"
#include <QFileInfo>

namespace iiSocietyContainer::detail {
QString canonicalGroupRoot(const QString &path) {
    const QFileInfo supplied(path);
    if (!supplied.isAbsolute() || !supplied.isDir() || supplied.isSymLink() || supplied.isJunction()) return {};
    const auto canonical = supplied.canonicalFilePath();
    if (canonical.isEmpty()) return {};
    const QFileInfo verified(canonical);
    if (!verified.isAbsolute() || !verified.isDir() || verified.isSymLink() || verified.isJunction()
        || verified.canonicalFilePath() != canonical) return {};
    return canonical;
}
}
