#include <sqlite3.h>

// This test-owned provider opener deliberately rejects every request. The
// inventory implementation is compiled into the test executable, so its full
// publication and lookup contract succeeds only if it opens SQLite through
// the same provider it uses for its subsequent SQLite operations.
namespace iiFileProvider::native {
int openDatabase(const char *, sqlite3 **database, int, const char *) {
    if (database) *database = nullptr;
    return SQLITE_CANTOPEN;
}
}
