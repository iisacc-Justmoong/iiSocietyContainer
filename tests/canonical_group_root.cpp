#include "../platform/apple/CanonicalGroupRoot.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <iostream>

int main(int argc, char **argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir fixture(QDir::current().filePath("group-root-XXXXXX"));
    if (!fixture.isValid() || !QDir().mkpath(fixture.filePath("real/child"))) return 1;
    const auto direct = fixture.filePath("real/child");
    const auto expected = QFileInfo(direct).canonicalFilePath();
    const auto canonical = iiSocietyContainer::detail::canonicalGroupRoot;
    if (expected.isEmpty() || canonical(direct + "/") != expected || canonical(direct) != expected) {
        std::cerr << "An OS-provided directory spelling did not resolve to its canonical root\n"; return 1;
    }
    QFile regular(fixture.filePath("file"));
    if (!regular.open(QIODevice::WriteOnly)) return 1;
    regular.close();
    if (!canonical(regular.fileName()).isEmpty() || !canonical(fixture.filePath("missing")).isEmpty()
        || !canonical(QStringLiteral("relative")).isEmpty()) {
        std::cerr << "A missing, relative, or non-directory group root was accepted\n"; return 1;
    }
#if defined(Q_OS_UNIX)
    const auto alias = fixture.filePath("alias");
    if (!QFile::link(fixture.filePath("real"), alias)) return 1;
    if (!canonical(alias).isEmpty() || canonical(alias + "/child") != expected) {
        std::cerr << "Final symlink rejection or trusted ancestor resolution failed\n"; return 1;
    }
#endif
    return 0;
}
