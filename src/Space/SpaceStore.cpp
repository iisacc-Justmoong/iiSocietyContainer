#include "SpaceStore.h"
#include <sqlite3.h>
#include <iiJson/Json.h>
#include <iiFileProviderNativeDevice.h>
#include <cctype>
#include <stdexcept>
#include <utility>
#include <type_traits>

namespace iiSocietyContainer {
namespace fs = std::filesystem;
namespace {
constexpr int applicationId = 0x53504345;
/// Raises a database error, allowing the public boundary to return it to the caller.
[[noreturn]] void fail(const std::string &message) { throw std::runtime_error(message); }
/// Owns one connection and enables referential integrity for every operation.
class Database final {
  public:
    explicit Database(const fs::path &path, bool create = false) {
        std::error_code ec;
        const auto directory = path.parent_path();
        const auto state = fs::symlink_status(directory, ec);
        if (ec || !fs::is_directory(state) || fs::is_symlink(state) ||
            fs::canonical(directory) != directory)
            fail("The Space directory changed or is redirected");
        ec.clear();
        const auto file = fs::symlink_status(path, ec);
        if (ec && ec != std::errc::no_such_file_or_directory)
            fail(ec.message());
        if (fs::exists(file) && (!fs::is_regular_file(file) || fs::is_symlink(file)))
            fail("The Space database changed or is redirected");
        const int flags =
            SQLITE_OPEN_READWRITE | SQLITE_OPEN_FULLMUTEX | (create ? SQLITE_OPEN_CREATE : 0);
        const auto utf8 = path.u8string();
        const std::string pathUtf8(utf8.begin(), utf8.end());
        if (sqlite3_open_v2(pathUtf8.c_str(), &db_, flags, nullptr) != SQLITE_OK) {
            std::string error = db_ ? sqlite3_errmsg(db_) : "Cannot open Space database";
            if (db_)
                sqlite3_close(db_);
            db_ = nullptr;
            fail(error);
        }
        sqlite3_busy_timeout(db_, 5000);
        exec("PRAGMA foreign_keys=ON");
    }
    ~Database() {
        if (db_)
            sqlite3_close(db_);
    }
    Database(const Database &) = delete;
    void exec(const char *sql) {
        char *message = nullptr;
        if (sqlite3_exec(db_, sql, nullptr, nullptr, &message) != SQLITE_OK) {
            std::string error = message ? message : sqlite3_errmsg(db_);
            sqlite3_free(message);
            fail(error);
        }
    }
    sqlite3 *get() const { return db_; }

  private:
    sqlite3 *db_ = nullptr;
};
/// Binds user data as parameters rather than composing SQL strings.
class Statement final {
  public:
    Statement(Database &db, const char *sql) : db_(db.get()) {
        if (sqlite3_prepare_v2(db_, sql, -1, &statement_, nullptr) != SQLITE_OK)
            fail(sqlite3_errmsg(db_));
    }
    ~Statement() { sqlite3_finalize(statement_); }
    void text(int i, const std::string &value) {
        if (sqlite3_bind_text(statement_, i, value.data(), int(value.size()), SQLITE_TRANSIENT) !=
            SQLITE_OK)
            fail(sqlite3_errmsg(db_));
    }
    void null(int i) {
        if (sqlite3_bind_null(statement_, i) != SQLITE_OK)
            fail(sqlite3_errmsg(db_));
    }
    void number(int i, std::int64_t value) {
        if (sqlite3_bind_int64(statement_, i, value) != SQLITE_OK)
            fail(sqlite3_errmsg(db_));
    }
    bool step() {
        int s = sqlite3_step(statement_);
        if (s == SQLITE_ROW)
            return true;
        if (s == SQLITE_DONE)
            return false;
        fail(sqlite3_errmsg(db_));
    }
    std::string text(int i) const {
        const auto *p = sqlite3_column_text(statement_, i);
        return p ? std::string(reinterpret_cast<const char *>(p),
                               sqlite3_column_bytes(statement_, i))
                 : std::string{};
    }
    std::int64_t number(int i) const { return sqlite3_column_int64(statement_, i); }

  private:
    sqlite3 *db_;
    sqlite3_stmt *statement_ = nullptr;
};
/// Ensures incomplete writes never survive an exception.
class Transaction final {
  public:
    explicit Transaction(Database &db, bool write = true) : db_(db) {
        db_.exec(write ? "BEGIN IMMEDIATE" : "BEGIN");
    }
    ~Transaction() {
        if (!done_) {
            try {
                db_.exec("ROLLBACK");
            } catch (...) {
            }
        }
    }
    void commit() {
        db_.exec("COMMIT");
        done_ = true;
    }

  private:
    Database &db_;
    bool done_ = false;
};
void valid(const std::string &value, const char *what) {
    if (value.empty() || value.size() > 4096 || value.find('\0') != std::string::npos)
        fail(std::string("Invalid ") + what);
}
void insertIdea(Database &d, const SpaceIdea &a) {
    valid(a.id, "idea ID");
    valid(a.sessionId, "session ID");
    valid(a.title, "idea title");
    if (a.revision != 1)
        fail("New idea revision must be 1");
    Statement q(d, "INSERT INTO ideas(id,session_id,title,content,provenance,evaluation,revision) "
                   "VALUES(?,?,?,?,?,?,1)");
    q.text(1, a.id);
    q.text(2, a.sessionId);
    q.text(3, a.title);
    q.text(4, a.content);
    q.text(5, a.provenance);
    q.text(6, a.evaluation);
    q.step();
}
void insertConnection(Database &d, const SpaceConnection &a) {
    valid(a.id, "connection ID");
    valid(a.sessionId, "session ID");
    valid(a.fromId, "source ID");
    valid(a.toId, "target ID");
    valid(a.relation, "relation");
    if (a.fromId == a.toId)
        fail("A connection needs distinct ideas");
    Statement q(d, "INSERT INTO connections(id,session_id,source_id,target_id,relation,evidence) "
                   "VALUES(?,?,?,?,?,?)");
    q.text(1, a.id);
    q.text(2, a.sessionId);
    q.text(3, a.fromId);
    q.text(4, a.toId);
    q.text(5, a.relation);
    q.text(6, a.evidence);
    q.step();
}
template <class T, class F> SpaceStore::Result<T> boundary(F &&f) {
    try {
        if constexpr (std::is_void_v<T>) {
            f();
            return {};
        } else
            return f();
    } catch (const std::exception &e) {
        return std::unexpected(e.what());
    }
}
template <class F> SpaceStore::Result<void> operation(const fs::path &path, F &&f) {
    return boundary<void>([&] {
        Database d(path);
        Transaction tx(d);
        f(d);
        tx.commit();
    });
}
} // namespace

SpaceStore::Result<SpaceStore> SpaceStore::open(const fs::path &root) {
    return boundary<SpaceStore>([&] {
        std::error_code ec;
        auto status = fs::symlink_status(root, ec);
        if (ec || !root.is_absolute() || root.lexically_normal() != root ||
            !fs::is_directory(status) || fs::is_symlink(status) || fs::canonical(root) != root)
            fail("The Society container root is unavailable or redirected");
        auto manifest = fs::symlink_status(root / ".society-drive.json", ec);
        if (ec || !fs::is_regular_file(manifest) || fs::is_symlink(manifest))
            fail("The Society drive manifest is unavailable");
        const auto parsed = ii::json::parse(
            iiFileProvider::native::File::read(root / ".society-drive.json", 65536));
        if (!parsed)
            fail("The Society drive manifest is invalid");
        const auto type = parsed->find("type"), identity = parsed->find("identifier"),
                   schema = parsed->find("schemaVersion");
        if (!type || !identity || !schema)
            fail("The Society drive manifest is incomplete");
        const auto typeValue = type->get().get<std::string>(),
                   idValue = identity->get().get<std::string>();
        const auto manifestVersion = schema->get().get<std::int64_t>();
        if (!typeValue || typeValue->get() != "SocietyDrive" || !idValue || !manifestVersion ||
            manifestVersion->get() != 1)
            fail("The Society drive manifest is invalid");
        const auto &containerId = idValue->get();
        if (containerId.size() != 36)
            fail("The Society drive identifier is invalid");
        for (std::size_t i = 0; i < containerId.size(); ++i) {
            if (i == 8 || i == 13 || i == 18 || i == 23) {
                if (containerId[i] != '-')
                    fail("The Society drive identifier is invalid");
            } else if (!std::isxdigit(static_cast<unsigned char>(containerId[i])))
                fail("The Society drive identifier is invalid");
        }
        const auto directory = root / "Space";
        ec.clear();
        auto ds = fs::symlink_status(directory, ec);
        if (ec && ec != std::errc::no_such_file_or_directory)
            fail(ec.message());
        if (!fs::exists(ds)) {
            ec.clear();
            fs::create_directory(directory, ec);
            if (ec)
                fail(ec.message());
            ds = fs::symlink_status(directory);
        }
        if (!fs::is_directory(ds) || fs::is_symlink(ds) || fs::canonical(directory) != directory)
            fail("The Space directory is unavailable or redirected");
        const auto path = directory / "spaces.sqlite3";
        ec.clear();
        auto s = fs::symlink_status(path, ec);
        if (ec && ec != std::errc::no_such_file_or_directory)
            fail(ec.message());
        bool existed = fs::exists(s);
        if (existed && (!fs::is_regular_file(s) || fs::is_symlink(s)))
            fail("The Space database is not a regular file");
        for (auto suffix : {"-wal", "-shm", "-journal"}) {
            ec.clear();
            auto side = fs::symlink_status(fs::path(path.string() + suffix), ec);
            if (!ec && fs::exists(side) && (!fs::is_regular_file(side) || fs::is_symlink(side)))
                fail("A Space database sidecar is redirected");
        }
        Database d(path, true);
        Transaction tx(d);
        Statement app(d, "PRAGMA application_id");
        app.step();
        auto id = app.number(0);
        if (id == 0 && !existed) {
            d.exec("PRAGMA application_id=1397769029");
            d.exec("PRAGMA user_version=1");
            d.exec("CREATE TABLE sessions(id TEXT PRIMARY KEY,title TEXT NOT NULL,goal TEXT NOT "
                   "NULL,status TEXT NOT NULL)");
            d.exec("CREATE TABLE ideas(id TEXT PRIMARY KEY,session_id TEXT NOT NULL,title TEXT NOT "
                   "NULL,content TEXT NOT NULL,provenance TEXT NOT NULL,evaluation TEXT NOT "
                   "NULL,revision INTEGER NOT NULL,UNIQUE(session_id,id),FOREIGN KEY(session_id) "
                   "REFERENCES sessions(id))");
            d.exec(
                "CREATE TABLE idea_revisions(idea_id TEXT NOT NULL,session_id TEXT NOT NULL,title "
                "TEXT NOT NULL,content TEXT NOT NULL,provenance TEXT NOT NULL,evaluation TEXT NOT "
                "NULL,revision INTEGER NOT NULL,PRIMARY KEY(idea_id,revision),FOREIGN "
                "KEY(session_id,idea_id) REFERENCES ideas(session_id,id) ON DELETE CASCADE)");
            d.exec("CREATE TRIGGER ideas_insert_revision AFTER INSERT ON ideas BEGIN INSERT INTO "
                   "idea_revisions "
                   "VALUES(new.id,new.session_id,new.title,new.content,new.provenance,new."
                   "evaluation,new.revision); END");
            d.exec("CREATE TRIGGER ideas_update_revision AFTER UPDATE ON ideas BEGIN INSERT INTO "
                   "idea_revisions "
                   "VALUES(new.id,new.session_id,new.title,new.content,new.provenance,new."
                   "evaluation,new.revision); END");
            d.exec("CREATE TABLE agents(id TEXT PRIMARY KEY,session_id TEXT NOT NULL,name TEXT NOT "
                   "NULL,status TEXT NOT NULL,UNIQUE(session_id,id),FOREIGN KEY(session_id) "
                   "REFERENCES sessions(id))");
            d.exec("CREATE TABLE activities(id TEXT PRIMARY KEY,session_id TEXT NOT NULL,agent_id "
                   "TEXT NOT NULL,idea_id TEXT,kind TEXT NOT NULL,summary TEXT NOT "
                   "NULL,recorded_at TEXT NOT NULL,FOREIGN KEY(session_id,agent_id) REFERENCES "
                   "agents(session_id,id),FOREIGN KEY(session_id,idea_id) REFERENCES "
                   "ideas(session_id,id))");
            d.exec(
                "CREATE TABLE connections(id TEXT PRIMARY KEY,session_id TEXT NOT NULL,source_id "
                "TEXT NOT NULL,target_id TEXT NOT NULL,relation TEXT NOT NULL,evidence TEXT NOT "
                "NULL,FOREIGN KEY(session_id,source_id) REFERENCES ideas(session_id,id),FOREIGN "
                "KEY(session_id,target_id) REFERENCES ideas(session_id,id))");
            d.exec("CREATE TABLE artifacts(id TEXT PRIMARY KEY,session_id TEXT NOT NULL,idea_id "
                   "TEXT NOT NULL,resource_id TEXT NOT NULL,revision_id TEXT NOT NULL,title TEXT "
                   "NOT NULL,FOREIGN KEY(session_id,idea_id) REFERENCES ideas(session_id,id))");
        } else if (id != applicationId)
            fail("The existing Space database is not managed by Society");
        Statement version(d, "PRAGMA user_version");
        version.step();
        if (version.number(0) != 1)
            fail("Unsupported Space database version");
        tx.commit();
        return SpaceStore(path);
    });
}
SpaceStore::Result<void> SpaceStore::createSession(const SpaceSession &a) const {
    return operation(database_, [&](Database &d) {
        valid(a.id, "session ID");
        valid(a.title, "session title");
        valid(a.status, "session status");
        Statement q(d, "INSERT INTO sessions VALUES(?,?,?,?)");
        q.text(1, a.id);
        q.text(2, a.title);
        q.text(3, a.goal);
        q.text(4, a.status);
        q.step();
    });
}
SpaceStore::Result<void> SpaceStore::updateSession(const SpaceSession &a) const {
    return operation(database_, [&](Database &d) {
        valid(a.id, "session ID");
        valid(a.title, "session title");
        valid(a.status, "session status");
        Statement q(d, "UPDATE sessions SET title=?,goal=?,status=? WHERE id=?");
        q.text(1, a.title);
        q.text(2, a.goal);
        q.text(3, a.status);
        q.text(4, a.id);
        q.step();
        if (sqlite3_changes(d.get()) != 1)
            fail("Space session not found");
    });
}
SpaceStore::Result<void> SpaceStore::removeSession(const std::string &id) const {
    return operation(database_, [&](Database &d) {
        valid(id, "session ID");
        Statement q(d, "DELETE FROM sessions WHERE id=?");
        q.text(1, id);
        q.step();
        if (sqlite3_changes(d.get()) != 1)
            fail("Space session not found");
    });
}
SpaceStore::Result<std::vector<SpaceSession>> SpaceStore::sessions() const {
    return boundary<std::vector<SpaceSession>>([&] {
        Database d(database_);
        Statement q(d, "SELECT id,title,goal,status FROM sessions ORDER BY id");
        std::vector<SpaceSession> r;
        while (q.step())
            r.push_back({q.text(0), q.text(1), q.text(2), q.text(3)});
        return r;
    });
}
SpaceStore::Result<SpaceGraph> SpaceStore::graph(const std::string &id) const {
    return boundary<SpaceGraph>([&] {
        valid(id, "session ID");
        Database d(database_);
        Transaction tx(d, false);
        SpaceGraph r;
        Statement s(d, "SELECT id,title,goal,status FROM sessions WHERE id=?");
        s.text(1, id);
        if (!s.step())
            fail("Space session not found");
        r.session = {s.text(0), s.text(1), s.text(2), s.text(3)};
        Statement a(d, "SELECT id,session_id,title,content,provenance,evaluation,revision FROM "
                       "ideas WHERE session_id=? ORDER BY id");
        a.text(1, id);
        while (a.step())
            r.ideas.push_back(
                {a.text(0), a.text(1), a.text(2), a.text(3), a.text(4), a.text(5), a.number(6)});
        Statement c(d, "SELECT id,session_id,source_id,target_id,relation,evidence FROM "
                       "connections WHERE session_id=? ORDER BY id");
        c.text(1, id);
        while (c.step())
            r.connections.push_back(
                {c.text(0), c.text(1), c.text(2), c.text(3), c.text(4), c.text(5)});
        Statement f(d, "SELECT id,session_id,idea_id,resource_id,revision_id,title FROM artifacts "
                       "WHERE session_id=? ORDER BY id");
        f.text(1, id);
        while (f.step())
            r.artifacts.push_back(
                {f.text(0), f.text(1), f.text(2), f.text(3), f.text(4), f.text(5)});
        Statement ag(d,
                     "SELECT id,session_id,name,status FROM agents WHERE session_id=? ORDER BY id");
        ag.text(1, id);
        while (ag.step())
            r.agents.push_back({ag.text(0), ag.text(1), ag.text(2), ag.text(3)});
        Statement ac(d, "SELECT id,session_id,agent_id,idea_id,kind,summary,recorded_at FROM "
                        "activities WHERE session_id=? ORDER BY recorded_at,id");
        ac.text(1, id);
        while (ac.step())
            r.activities.push_back({ac.text(0), ac.text(1), ac.text(2), ac.text(3), ac.text(4),
                                    ac.text(5), ac.text(6)});
        tx.commit();
        return r;
    });
}
SpaceStore::Result<void> SpaceStore::createAgent(const SpaceAgent &a) const {
    return operation(database_, [&](Database &d) {
        valid(a.id, "agent ID");
        valid(a.sessionId, "session ID");
        valid(a.name, "agent name");
        valid(a.status, "agent status");
        Statement q(d, "INSERT INTO agents VALUES(?,?,?,?)");
        q.text(1, a.id);
        q.text(2, a.sessionId);
        q.text(3, a.name);
        q.text(4, a.status);
        q.step();
    });
}
SpaceStore::Result<void> SpaceStore::updateAgent(const SpaceAgent &a) const {
    return operation(database_, [&](Database &d) {
        valid(a.id, "agent ID");
        valid(a.sessionId, "session ID");
        valid(a.name, "agent name");
        valid(a.status, "agent status");
        Statement q(d, "UPDATE agents SET name=?,status=? WHERE session_id=? AND id=?");
        q.text(1, a.name);
        q.text(2, a.status);
        q.text(3, a.sessionId);
        q.text(4, a.id);
        q.step();
        if (sqlite3_changes(d.get()) != 1)
            fail("Agent not found");
    });
}
SpaceStore::Result<void> SpaceStore::removeAgent(const std::string &session,
                                                 const std::string &id) const {
    return operation(database_, [&](Database &d) {
        valid(session, "session ID");
        valid(id, "agent ID");
        Statement q(d, "DELETE FROM agents WHERE session_id=? AND id=?");
        q.text(1, session);
        q.text(2, id);
        q.step();
        if (sqlite3_changes(d.get()) != 1)
            fail("Agent not found");
    });
}
SpaceStore::Result<void> SpaceStore::recordActivity(const SpaceActivity &a) const {
    return operation(database_, [&](Database &d) {
        valid(a.id, "activity ID");
        valid(a.sessionId, "session ID");
        valid(a.agentId, "agent ID");
        valid(a.kind, "activity kind");
        valid(a.recordedAt, "activity time");
        Statement q(d, "INSERT INTO activities VALUES(?,?,?,?,?,?,?)");
        q.text(1, a.id);
        q.text(2, a.sessionId);
        q.text(3, a.agentId);
        if (a.ideaId.empty())
            q.null(4);
        else
            q.text(4, a.ideaId);
        q.text(5, a.kind);
        q.text(6, a.summary);
        q.text(7, a.recordedAt);
        q.step();
    });
}
SpaceStore::Result<void> SpaceStore::removeActivity(const std::string &session,
                                                    const std::string &id) const {
    return operation(database_, [&](Database &d) {
        valid(session, "session ID");
        valid(id, "activity ID");
        Statement q(d, "DELETE FROM activities WHERE session_id=? AND id=?");
        q.text(1, session);
        q.text(2, id);
        q.step();
        if (sqlite3_changes(d.get()) != 1)
            fail("Activity not found");
    });
}
SpaceStore::Result<std::vector<SpaceIdea>> SpaceStore::ideaRevisions(const std::string &session,
                                                                     const std::string &id) const {
    return boundary<std::vector<SpaceIdea>>([&] {
        valid(session, "session ID");
        valid(id, "idea ID");
        Database d(database_);
        Statement q(d, "SELECT idea_id,session_id,title,content,provenance,evaluation,revision "
                       "FROM idea_revisions WHERE session_id=? AND idea_id=? ORDER BY revision");
        q.text(1, session);
        q.text(2, id);
        std::vector<SpaceIdea> r;
        while (q.step())
            r.push_back(
                {q.text(0), q.text(1), q.text(2), q.text(3), q.text(4), q.text(5), q.number(6)});
        if (r.empty())
            fail("Idea not found");
        return r;
    });
}
SpaceStore::Result<void> SpaceStore::createIdea(const SpaceIdea &a) const {
    return operation(database_, [&](Database &d) { insertIdea(d, a); });
}
SpaceStore::Result<void> SpaceStore::updateIdea(const SpaceIdea &a, std::int64_t expected) const {
    return operation(database_, [&](Database &d) {
        valid(a.id, "idea ID");
        valid(a.sessionId, "session ID");
        valid(a.title, "idea title");
        if (expected < 1)
            fail("Invalid base revision");
        Statement q(
            d, "UPDATE ideas SET title=?,content=?,provenance=?,evaluation=?,revision=revision+1 "
               "WHERE id=? AND session_id=? AND revision=?");
        q.text(1, a.title);
        q.text(2, a.content);
        q.text(3, a.provenance);
        q.text(4, a.evaluation);
        q.text(5, a.id);
        q.text(6, a.sessionId);
        q.number(7, expected);
        q.step();
        if (sqlite3_changes(d.get()) != 1)
            fail("Idea revision conflict or idea not found");
    });
}
SpaceStore::Result<void> SpaceStore::removeIdea(const std::string &session,
                                                const std::string &id) const {
    return operation(database_, [&](Database &d) {
        valid(session, "session ID");
        valid(id, "idea ID");
        Statement q(d, "DELETE FROM ideas WHERE session_id=? AND id=?");
        q.text(1, session);
        q.text(2, id);
        q.step();
        if (sqlite3_changes(d.get()) != 1)
            fail("Idea not found");
    });
}
SpaceStore::Result<void> SpaceStore::createConnection(const SpaceConnection &a) const {
    return operation(database_, [&](Database &d) { insertConnection(d, a); });
}
SpaceStore::Result<void> SpaceStore::removeConnection(const std::string &session,
                                                      const std::string &id) const {
    return operation(database_, [&](Database &d) {
        valid(session, "session ID");
        valid(id, "connection ID");
        Statement q(d, "DELETE FROM connections WHERE session_id=? AND id=?");
        q.text(1, session);
        q.text(2, id);
        q.step();
        if (sqlite3_changes(d.get()) != 1)
            fail("Connection not found");
    });
}
SpaceStore::Result<void> SpaceStore::createArtifact(const SpaceArtifact &a) const {
    return operation(database_, [&](Database &d) {
        valid(a.id, "artifact ID");
        valid(a.sessionId, "session ID");
        valid(a.ideaId, "idea ID");
        valid(a.resourceId, "resource ID");
        valid(a.revisionId, "revision ID");
        Statement q(d, "INSERT INTO artifacts VALUES(?,?,?,?,?,?)");
        q.text(1, a.id);
        q.text(2, a.sessionId);
        q.text(3, a.ideaId);
        q.text(4, a.resourceId);
        q.text(5, a.revisionId);
        q.text(6, a.title);
        q.step();
    });
}
SpaceStore::Result<void> SpaceStore::removeArtifact(const std::string &session,
                                                    const std::string &id) const {
    return operation(database_, [&](Database &d) {
        valid(session, "session ID");
        valid(id, "artifact ID");
        Statement q(d, "DELETE FROM artifacts WHERE session_id=? AND id=?");
        q.text(1, session);
        q.text(2, id);
        q.step();
        if (sqlite3_changes(d.get()) != 1)
            fail("Artifact not found");
    });
}
SpaceStore::Result<void> SpaceStore::mergeIdeas(const SpaceIdea &a, const std::string &left,
                                                const std::string &right, const std::string &l,
                                                const std::string &r) const {
    return operation(database_, [&](Database &d) {
        if (left == right)
            fail("Merge requires two distinct ideas");
        insertIdea(d, a);
        insertConnection(d, {l, a.sessionId, left, a.id, "merged-into", ""});
        insertConnection(d, {r, a.sessionId, right, a.id, "merged-into", ""});
    });
}
} // namespace iiSocietyContainer
