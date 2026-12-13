#include "FileRepository.h"
#include "FileTree.h"
#include "src/ManagedOntologyProperties.h"
#include "src/Storage/ExclusiveDirectoryMove.h"
#include <ObjectSource.h>
#include <DirectoryMetadataIndex.h>
#include <TemporaryLease.h>
#include <iiFileProviderStorage.h>
#include <iiFileProviderNative.h>
#include <iiFileProviderNativeDevice.h>
#include <iiFileProviderPresentation.h>
#include <iiJson/Json.h>
#include <sqlite3.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <map>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>
#include <vector>

namespace iiSocietyContainer {
using namespace iiFileProvider;
namespace fs = std::filesystem;
namespace {
[[noreturn]] void fail(const std::string &message) { throw std::runtime_error("Society files: " + message); }
std::string text(const fs::path &p) { const auto u = p.generic_u8string(); return {u.begin(), u.end()}; }
fs::path pathFromText(const std::string &p) { return fs::path(std::u8string(p.begin(), p.end())); }
/// Open an already-created directory metadata owner without creating one.
/// A redirected or corrupt index is an error, never permission to adopt files.
std::unique_ptr<DirectoryMetadataIndex> directoryMetadata(const fs::path &root) {
    const auto path=root/".iisacc-file-provider"/"metadata-paths.sqlite3";
    std::error_code error;const auto status=fs::symlink_status(path,error);
    if(error && error!=std::errc::no_such_file_or_directory)fail(error.message());
    if(!fs::exists(status) && !fs::is_symlink(status))return {};
    if(fs::is_symlink(status) || !fs::is_regular_file(status))fail("directory metadata index is redirected");
    return std::make_unique<DirectoryMetadataIndex>(root,DirectoryMetadataIndex::Access::ReadOnly);
}
/// Do not start an empty fixed store while an old provider database remains.
/// This recognizes legacy names only; it never generates or moves them.
bool hasUnmigratedProvider(const fs::path &state) {
    std::error_code error;
    const auto oldDatabase=fs::symlink_status(state/"objects.sqlite3",error);
    if(error && error!=std::errc::no_such_file_or_directory)fail(error.message());
    if(fs::exists(oldDatabase) || fs::is_symlink(oldDatabase))return true;
    for(fs::directory_iterator it(state,error),end;it!=end;it.increment(error)) {
        if(error)fail(error.message());
        const auto name=text(it->path().filename());
        if(name.size()!=64 || !std::ranges::all_of(name,[](unsigned char c) {
            return (c>='0' && c<='9') || (c>='a' && c<='f');
        }))continue;
        const auto status=it->symlink_status(error);
        if(error)fail(error.message());
        if(fs::is_symlink(status))return true;
        if(!fs::is_directory(status))continue;
        const auto database=fs::symlink_status(it->path()/"objects.sqlite3",error);
        if(error && error!=std::errc::no_such_file_or_directory)fail(error.message());
        if(fs::exists(database) || fs::is_symlink(database))return true;
        error.clear();
    }
    if(error)fail(error.message());
    return false;
}
/// Reject redirected or uncheckpointed SQLite sidecars before an offline move.
/// A read-only immutable connection must never silently ignore pending WAL data.
void requireEmptyLegacyJournals(const fs::path &database) {
    for(const auto *suffix:{"-wal","-journal","-shm"}) {
        auto sidecar=database;sidecar+=suffix;
        std::error_code error;
        const auto status=fs::symlink_status(sidecar,error);
        if(error==std::errc::no_such_file_or_directory)continue;
        if(error)fail(error.message());
        if(!fs::exists(status) && !fs::is_symlink(status))continue;
        if(fs::is_symlink(status) || !fs::is_regular_file(status))fail("legacy SQLite sidecar is redirected");
        if(std::string_view(suffix)!="-shm" && fs::file_size(sidecar)!=0)
            fail("legacy SQLite journal is not empty; stop and checkpoint the writer before migration");
    }
}
/// Open only the stable main database with immutable SQLite semantics. The
/// caller holds cooperative leases and has required all clients to stop.
void verifyLegacyObjectStore(const fs::path &directory,const std::string &container) {
    const auto database=directory/"objects.sqlite3";
    const auto status=fs::symlink_status(database);
    if(fs::is_symlink(status) || !fs::is_regular_file(status) || fs::canonical(database)!=database)
        fail("legacy object database is unavailable or redirected");
    requireEmptyLegacyJournals(database);
    const auto native=database.generic_u8string();
    constexpr char hex[]="0123456789ABCDEF";
    std::string uri="file:";
    for(const unsigned char c:native) {
        if((c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') ||
           c=='/' || c==':' || c=='-' || c=='_' || c=='.' || c=='~') uri+=char(c);
        else {uri+='%';uri+=hex[c>>4];uri+=hex[c&15];}
    }
    uri+="?immutable=1";
    sqlite3 *raw=nullptr;
    int flags=SQLITE_OPEN_READONLY|SQLITE_OPEN_URI|SQLITE_OPEN_FULLMUTEX;
#ifdef SQLITE_OPEN_NOFOLLOW
    flags|=SQLITE_OPEN_NOFOLLOW;
#endif
    const auto opened=sqlite3_open_v2(uri.c_str(),&raw,flags,nullptr);
    struct Close {sqlite3 *db;~Close(){if(db)sqlite3_close(db);}} close{raw};
    if(opened!=SQLITE_OK || !raw)fail("cannot open immutable legacy object database");
    const auto integer=[&](const char *query) {
        sqlite3_stmt *rawStatement=nullptr;
        if(sqlite3_prepare_v2(raw,query,-1,&rawStatement,nullptr)!=SQLITE_OK)fail("cannot inspect legacy object database");
        struct Finalize {sqlite3_stmt *statement;~Finalize(){sqlite3_finalize(statement);}} done{rawStatement};
        if(sqlite3_step(rawStatement)!=SQLITE_ROW)fail("legacy object database header is unavailable");
        return sqlite3_column_int64(rawStatement,0);
    };
    if(integer("PRAGMA application_id")!=1397703242 || integer("PRAGMA user_version")<3 ||
       integer("PRAGMA user_version")>5) fail("unrecognized legacy object database format");
    sqlite3_stmt *rawStatement=nullptr;
    if(sqlite3_prepare_v2(raw,"SELECT container_key FROM store",-1,&rawStatement,nullptr)!=SQLITE_OK)
        fail("legacy object database identity is unavailable");
    struct Finalize {sqlite3_stmt *statement;~Finalize(){sqlite3_finalize(statement);}} done{rawStatement};
    if(sqlite3_step(rawStatement)!=SQLITE_ROW || sqlite3_column_type(rawStatement,0)!=SQLITE_TEXT)
        fail("legacy object database identity is unavailable");
    const auto *identity=sqlite3_column_text(rawStatement,0);
    const auto length=sqlite3_column_bytes(rawStatement,0);
    if(!identity || length<0 || std::string(reinterpret_cast<const char *>(identity),std::size_t(length))!=container ||
       sqlite3_step(rawStatement)!=SQLITE_DONE) fail("legacy object database identity does not match");
    requireEmptyLegacyJournals(database);
}
/// Some SQLite builds cannot open an idle WAL-mode database read-only until
/// its empty coordination files exist. Prepare only those disposable files;
/// query-only mode prevents modifying records or checkpointing historical data.
void prepareLegacyReadSidecars(const fs::path &directory,const std::string &container) {
    const auto database=directory/"objects.sqlite3";
    const auto present=[&](const char *suffix) {
        auto sidecar=database;sidecar+=suffix;
        const auto status=fs::symlink_status(sidecar);
        return fs::is_regular_file(status) && !fs::is_symlink(status);
    };
    if(present("-wal") && present("-shm"))return;
    const auto filename=database.generic_u8string();
    sqlite3 *raw=nullptr;
    int flags=SQLITE_OPEN_READWRITE|SQLITE_OPEN_FULLMUTEX;
#ifdef SQLITE_OPEN_NOFOLLOW
    flags|=SQLITE_OPEN_NOFOLLOW;
#endif
    const auto opened=sqlite3_open_v2(reinterpret_cast<const char *>(filename.c_str()),&raw,flags,nullptr);
    struct Close {sqlite3 *db;~Close(){if(db)sqlite3_close(db);}} close{raw};
    if(opened!=SQLITE_OK || !raw)fail("cannot prepare legacy SQLite coordination files");
    int persistent=1;
    if(sqlite3_file_control(raw,"main",SQLITE_FCNTL_PERSIST_WAL,&persistent)!=SQLITE_OK ||
       sqlite3_exec(raw,"PRAGMA query_only=ON",nullptr,nullptr,nullptr)!=SQLITE_OK)
        fail("cannot protect legacy SQLite coordination files");
    sqlite3_stmt *statement=nullptr;
    if(sqlite3_prepare_v2(raw,"SELECT container_key FROM store",-1,&statement,nullptr)!=SQLITE_OK)
        fail("legacy object database identity is unavailable");
    struct Finalize {sqlite3_stmt *statement;~Finalize(){sqlite3_finalize(statement);}} done{statement};
    if(sqlite3_step(statement)!=SQLITE_ROW || sqlite3_column_type(statement,0)!=SQLITE_TEXT)
        fail("legacy object database identity is unavailable");
    const auto *identity=sqlite3_column_text(statement,0);
    const auto length=sqlite3_column_bytes(statement,0);
    if(!identity || length<0 || std::string(reinterpret_cast<const char *>(identity),std::size_t(length))!=container ||
       sqlite3_step(statement)!=SQLITE_DONE) fail("legacy object database identity does not match");
}
bool below(const fs::path &p, const fs::path &root) {
    const auto rel = p.lexically_relative(root); return !rel.empty() && *rel.begin() != ".." && !rel.is_absolute();
}
bool selected(const std::string &path, const std::string &prefix) { return path == prefix || path.starts_with(prefix + '/'); }
bool visible(const fs::path &path) {
    for (const auto &part : path) {
        const auto name = text(part);
        if (name.empty() || name[0] == '.' || name == ".." || name.find_first_of("\\:\0", 0, 3) != std::string::npos
            || native::Presentation::isControlFile(part)) return false;
    }
    return !path.empty() && !path.is_absolute();
}
// A project directory is a single provider item; its internal metadata and
// assets have their own identity and history inside the package.
bool inProjectPackage(const fs::path &path) {
    return std::ranges::any_of(path, [](const auto &part) { return part.extension() == ".iiproject"; });
}
constexpr std::array<const char *, 8> colors{"none", "red", "orange", "yellow", "green", "blue", "purple", "gray"};
constexpr auto defaultEntitlement = R"({"schemaVersion":1,"status":"unassigned","grants":[]})";

// Foreground operations hold a shared intent lease while waiting for and
// executing the repository operation. Background work polls the corresponding
// exclusive lease and cooperatively abandons its current atomic unit when a
// foreground writer arrives. The leases work across processes as well as
// independent repository facades in one process.
class BackgroundGate {
public:
    BackgroundGate(std::vector<fs::path> directories, std::stop_token stop) : m_directories(std::move(directories)), m_stop(stop),
        m_monitor([this](std::stop_token shutdown) { monitor(shutdown); }) {}
    ~BackgroundGate() { m_monitor.request_stop(); m_changed.notify_all(); }
    std::stop_token next() {
        std::unique_lock lock(m_mutex);
        while ((!m_sampled || m_pending) && !m_stop.stop_requested() && !m_failed)
            m_changed.wait_for(lock, std::chrono::milliseconds(20));
        if (m_stop.stop_requested()) fail("background operation cancelled");
        if (m_failed) fail("cannot inspect foreground operation priority");
        m_interrupted = false;
        m_active = std::stop_source{};
        return m_active.get_token();
    }
    bool interrupted() const { std::lock_guard lock(m_mutex); return m_interrupted; }
private:
    void monitor(std::stop_token shutdown) noexcept {
        while (!shutdown.stop_requested()) {
            std::optional<std::stop_source> cancel;
            try {
                bool pending = false;
                for (const auto &directory : m_directories) {
                    TemporaryLease probe(directory, TemporaryLease::Mode::TryExclusive);
                    if (!probe.locked()) { pending = true; break; }
                }
                std::lock_guard lock(m_mutex);
                m_sampled = true; m_pending = pending;
                if (m_pending || m_stop.stop_requested()) {
                    m_interrupted = m_pending;
                    cancel = m_active;
                }
            } catch (...) {
                std::lock_guard lock(m_mutex);
                m_failed = true; cancel = m_active;
            }
            // stop callbacks are arbitrary client code and must not run while
            // the gate mutex or the priority probe is held.
            if (cancel) cancel->request_stop();
            m_changed.notify_all();
            std::unique_lock lock(m_mutex);
            m_changed.wait_for(lock, std::chrono::milliseconds(20), [&] { return shutdown.stop_requested(); });
        }
    }
    std::vector<fs::path> m_directories;
    std::stop_token m_stop;
    mutable std::mutex m_mutex;
    std::condition_variable m_changed;
    bool m_sampled = false, m_pending = false, m_interrupted = false, m_failed = false;
    std::stop_source m_active;
    std::jthread m_monitor;
};

// Validate with the SQLite JSON parser already used by the object store. Do not
// silently accept duplicate keys: their interpretation varies between readers.
void validateEntitlement(const std::string &document) {
    if (document.empty() || document.size() > 65536 || document.find('\0') != std::string::npos)
        fail("invalid entitlement JSON size");
    sqlite3 *db = nullptr;
    if (sqlite3_open(":memory:", &db) != SQLITE_OK) {
        if (db) sqlite3_close(db);
        fail("cannot validate entitlement JSON");
    }
    struct Database { sqlite3 *db; ~Database() { sqlite3_close(db); } } cleanup{db};
    const auto run = [&](const char *sql) {
        sqlite3_stmt *statement = nullptr;
        if (sqlite3_prepare_v2(db, sql, -1, &statement, nullptr) != SQLITE_OK) fail("entitlement JSON parser unavailable");
        struct Finalize { sqlite3_stmt *statement; ~Finalize() { sqlite3_finalize(statement); } } done{statement};
        if (sqlite3_bind_text(statement, 1, document.data(), int(document.size()), SQLITE_TRANSIENT) != SQLITE_OK ||
            sqlite3_step(statement) != SQLITE_ROW) fail("invalid entitlement JSON");
        return sqlite3_column_int(statement, 0) == 1;
    };
    if (!run("SELECT json_valid(?1)") ||
        !run("SELECT json_type(?1)='object' AND NOT EXISTS(SELECT 1 FROM json_tree(?1) WHERE key IS NOT NULL GROUP BY parent,key HAVING count(*)>1)"))
        fail("entitlement must be a JSON object without duplicate keys");
}
void validateRelation(const ResourceRelation &relation) {
    const std::array parts{std::pair{&relation.id, std::size_t(512)}, std::pair{&relation.revision, std::size_t(512)},
                           std::pair{&relation.locator, std::size_t(2048)}};
    for (const auto &[part, limit] : parts)
        if (part->empty() || part->size() > limit || part->find_first_of("\r\n\0", 0, 3) != std::string::npos)
            fail("invalid resource relation");
}
std::string encodeRelation(const ResourceRelation &value) {
    validateRelation(value); return value.id + '\n' + value.revision + '\n' + value.locator;
}
ResourceRelation decodeRelation(const std::string &value) {
    const auto first = value.find('\n');
    const auto second = first == std::string::npos ? first : value.find('\n', first + 1);
    if (first == std::string::npos || second == std::string::npos) fail("invalid stored resource relation");
    ResourceRelation out{value.substr(0,first), value.substr(first+1,second-first-1), value.substr(second+1)};
    validateRelation(out); return out;
}
std::string encodeAttribute(const std::string &key, const std::string &value) {
    if (key.empty() || key.size() > 512 || value.size() > 4096 ||
        key.find('\0') != std::string::npos || value.find('\0') != std::string::npos)
        fail("invalid resource attribute");
    return std::to_string(key.size()) + ':' + key + value;
}
std::pair<std::string, std::string> decodeAttribute(const std::string &text) {
    const auto colon = text.find(':');
    if (colon == std::string::npos) fail("invalid stored resource attribute");
    std::size_t count = 0;
    const auto parsed = std::from_chars(text.data(), text.data() + colon, count);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + colon || count > text.size() - colon - 1)
        fail("invalid stored resource attribute");
    auto key = text.substr(colon + 1, count);
    auto value = text.substr(colon + 1 + count);
    if (encodeAttribute(key, value) != text) fail("noncanonical stored resource attribute");
    return {std::move(key), std::move(value)};
}
std::vector<OntologyStatement> statements(const OntologyFileSystem &graph, const OntologyResource &subject) {
    std::vector<OntologyStatement> result; std::int64_t after = 0;
    for (;;) {
        const auto page = graph.statements(subject, after, 256);
        if (page.empty()) return result;
        result.insert(result.end(), page.begin(), page.end()); after = page.back().sequence;
    }
}
std::string textValue(const std::vector<OntologyStatement> &values, std::string_view key) {
    for (const auto &item : values) if (item.propertyKey == key)
        if (const auto *value = std::get_if<std::string>(&item.value.data)) return *value;
    return {};
}
}
class FileRepository::Impl {
public:
    fs::path root, directory;
    std::vector<FileRepositorySection> sections;
    FileRepositoryContext context;
    Access access;
    std::function<bool()> available;
    std::unique_ptr<ObjectStore> store;
    std::unique_ptr<OntologyFileSystem> graph;
    mutable std::map<std::string, std::unique_ptr<FileCatalog>> catalogs;
    std::string session;
    // Repository workers own their facade on one thread. Definitions are
    // checked once per facade, rather than preparing 15 schema queries for
    // every file in a large intake. The graph still validates every write.
    bool resourceSchemaChecked = false;
    bool background = false;
    unsigned lockDepth = 0;
    std::unique_ptr<TemporaryLease> lease;
    struct Operation {
        Impl &owner;
        std::unique_ptr<TemporaryLease> foregroundIntent;
        explicit Operation(Impl &owner, std::stop_token stop = {}) : owner(owner) {
            if (owner.access == Access::ReadOnly) fail("read-only repository");
            if (owner.lockDepth) { ++owner.lockDepth; return; }
            if (!owner.background)
                foregroundIntent = std::make_unique<TemporaryLease>(owner.directory / "foreground",
                    TemporaryLease::Mode::Shared);
            const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(30);
            do {
                if (stop.stop_requested()) fail("repository operation cancelled");
                auto candidate = std::make_unique<TemporaryLease>(owner.directory / "operations", TemporaryLease::Mode::TryExclusive);
                if (candidate->locked()) { owner.lease = std::move(candidate); owner.lockDepth = 1; return; }
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            } while (std::chrono::steady_clock::now() < until);
            fail("another repository operation is still active");
        }
        ~Operation() { if (!--owner.lockDepth) owner.lease.reset(); }
    };
    void check() const {
        if ((available && !available()) || !fs::is_directory(root) || fs::canonical(root) != root)
            fail("container is unavailable or replaced");
        for (const auto &part : sections)
            if (!fs::is_directory(part.directory) || fs::canonical(part.directory) != part.directory)
                fail("section is unavailable or redirected");
    }
    const FileRepositorySection &section(const std::string &key) const {
        const auto it = std::ranges::find(sections, key, &FileRepositorySection::key);
        if (it == sections.end()) fail("unknown section"); return *it;
    }
    std::pair<const FileRepositorySection *, std::string> split(const std::string &path) const {
        const auto slash = path.find('/');
        if (slash == std::string::npos || !visible(pathFromText(path))) fail("invalid public file path");
        return {&section(path.substr(0, slash)), path.substr(slash + 1)};
    }
    fs::path path(const std::string &logical) const {
        const auto [part, relative] = split(logical);
        const auto p = part->directory / pathFromText(relative);
        auto current = part->directory;
        for (const auto &leaf : pathFromText(relative)) {
            current /= leaf; std::error_code ec; const auto status = fs::symlink_status(current, ec);
            if (ec && ec != std::errc::no_such_file_or_directory) fail(ec.message());
            if (fs::exists(status) && (fs::is_symlink(status) || fs::canonical(current) != current)) fail("redirected public path");
        }
        return p;
    }
    FileCatalog &catalog(const std::string &key) const {
        auto &value = catalogs[key];
        if (!value) value = std::make_unique<FileCatalog>(section(key).directory,
            access == Access::ReadOnly ? FileCatalog::Access::ReadOnly : FileCatalog::Access::Create,
            FileRepository::classificationDirectory(root, key));
        return *value;
    }
    const std::string &begin() {
        check();
        if (access == Access::ReadOnly) fail("read-only repository");
        if (context.author.origin.empty()) context.author.origin = "local:unknown";
        if (context.author.subject.empty()) context.author.subject = "unknown";
        if (context.device.empty()) context.device = "unknown";
        if (session.empty()) session = store->beginSession(context.author, context.device, context.description, context.work).key;
        return session;
    }
    void apply(const std::vector<OntologyChange> &changes) {
        // External graph editors still use CAS. A conflicting transaction fails
        // this projection; the next intake recomputes its idempotent facts.
        graph->apply(changes, graph->revision(), begin());
    }
    fs::path entitlementPath(const std::string &key) const {
        return directory / "entitlements" / (iiFileProvider::native::sha256(key) + ".json");
    }
    void ensureEntitlement(const std::string &key, const std::string &document) {
        const auto folder = directory / "entitlements";
        std::error_code ec;
        auto state = fs::symlink_status(folder, ec);
        if (ec == std::errc::no_such_file_or_directory || (!ec && !fs::exists(state))) {
            iiFileProvider::native::createDirectory(folder);
            ec.clear(); state = fs::symlink_status(folder, ec);
        }
        if (ec || !fs::is_directory(state) || fs::is_symlink(state) || fs::canonical(folder) != folder)
            fail("entitlement directory is unavailable or redirected");
        const auto file = entitlementPath(key);
        ec.clear(); state = fs::symlink_status(file, ec);
        if (ec == std::errc::no_such_file_or_directory || (!ec && !fs::exists(state))) {
            iiFileProvider::native::File::create(file, document);
            return;
        }
        if (ec || !fs::is_regular_file(state) || fs::is_symlink(state) || fs::canonical(file) != file)
            fail("entitlement file is unavailable or redirected");
        if (iiFileProvider::native::File::read(file, 65536) != document)
            fail("entitlement file differs from the indexed document; preserve and reconcile it explicitly");
    }
    void project(const ObjectRecord &file, const RawEnvelope &raw, const FileMetadata &metadata, const std::string &catalogKey) {
        std::vector<OntologyChange> changes;
        if (!graph->ontologyClass(FileRepository::fileClass)) {
            changes = {OntologyClass{FileRepository::fileClass, "Society file", "", {}},
                OntologyClass{FileRepository::rawClass, "RAW original", "", {}},
                OntologyProperty{"society:original", "Original", OntologyValueKind::Resource, FileRepository::fileClass, FileRepository::rawClass, true}};
            for (const auto *key : {"section", "name", "title", "color", "mediaType"})
                changes.emplace_back(OntologyProperty{std::string("society:") + key, key, OntologyValueKind::Text, FileRepository::fileClass, "", true});
            for (const auto *key : {"keyword", "collection"})
                changes.emplace_back(OntologyProperty{std::string("society:") + key, key, OntologyValueKind::Text, FileRepository::fileClass});
            changes.emplace_back(OntologyProperty{"society:rating", "Rating", OntologyValueKind::Integer, FileRepository::fileClass, "", true});
        }
        if (!graph->property("society:catalogKey")) changes.emplace_back(OntologyProperty{"society:catalogKey", "Catalog identity", OntologyValueKind::Text, FileRepository::fileClass, "", true});
        if (!resourceSchemaChecked) {
            for (const auto *key : {"resourceId", "containerId", "contentRevision", "contentSha256", "originalSha256", "recordValidation", "location", "entitlement", "entitlementSha256"}) {
                const auto property = std::string("society:") + key;
                if (!graph->property(property)) changes.emplace_back(OntologyProperty{property, key, OntologyValueKind::Text, FileRepository::fileClass, "", true});
            }
            for (const auto *key : {"contentRevisionHistory", "jobId", "replicaId", "replicaRecord", "publicationId", "publicationRecord", "attribute"}) {
                const auto property = std::string("society:") + key;
                if (!graph->property(property)) changes.emplace_back(OntologyProperty{property, key, OntologyValueKind::Text, FileRepository::fileClass});
            }
        }
        const auto subject = OntologyResource::file(file.key);
        const auto original = OntologyResource::file(raw.record.key);
        changes.emplace_back(OntologyTypeAssignment{subject, FileRepository::fileClass});
        changes.emplace_back(OntologyTypeAssignment{original, FileRepository::rawClass});
        const auto existing = statements(*graph, subject);
        auto contentRevision = textValue(existing, "society:contentRevision");
        if (contentRevision.empty() || textValue(existing, "society:contentSha256") != file.sha256)
            contentRevision = file.key + "@" + std::to_string(file.version);
        const auto entitlement = textValue(existing, "society:entitlement").empty()
            ? std::string(defaultEntitlement) : textValue(existing, "society:entitlement");
        std::vector<OntologyAssertion> wanted{
            {subject, "society:original", OntologyValue::resource(original)},
            {subject, "society:catalogKey", OntologyValue::text(catalogKey)},
            {subject, "society:section", OntologyValue::text(split(file.path).first->key)},
            {subject, "society:name", OntologyValue::text(text(pathFromText(file.path).filename()))},
            {subject, "society:title", OntologyValue::text(metadata.title)},
            {subject, "society:color", OntologyValue::text(colors.at(static_cast<unsigned>(metadata.color)))},
            {subject, "society:rating", OntologyValue::integer(metadata.rating)},
            {subject, "society:mediaType", OntologyValue::text(raw.metadata.mediaType)},
            {subject, "society:resourceId", OntologyValue::text(file.key)},
            {subject, "society:containerId", OntologyValue::text(store->containerKey())},
            {subject, "society:contentRevision", OntologyValue::text(contentRevision)},
            {subject, "society:contentSha256", OntologyValue::text(file.sha256)},
            {subject, "society:originalSha256", OntologyValue::text(raw.record.sha256)},
            {subject, "society:entitlementSha256", OntologyValue::text(iiFileProvider::native::sha256(entitlement))},
            {subject, "society:recordValidation", OntologyValue::text(file.validationKey)},
            {subject, "society:location", OntologyValue::text(file.path)}};
        for (const auto &word : metadata.keywords) wanted.push_back({subject, "society:keyword", OntologyValue::text(word)});
        for (const auto &collection : metadata.collections) wanted.push_back({subject, "society:collection", OntologyValue::text(collection)});
        for (const auto &old : existing) if (detail::managedOntologyProperty(old.propertyKey)
            && std::ranges::none_of(wanted, [&](const auto &n) { return n.propertyKey == old.propertyKey && n.value == old.value; }))
            changes.emplace_back(OntologyAssertion{subject, old.propertyKey, old.value, false});
        for (const auto &next : wanted) if (std::ranges::none_of(existing, [&](const auto &old) { return next.propertyKey == old.propertyKey && next.value == old.value; }))
            changes.emplace_back(next);
        const auto addOnce = [&](const char *key, const std::string &value) {
            if (std::ranges::none_of(existing, [&](const auto &old) {
                    return old.propertyKey == key && old.value == OntologyValue::text(value);
                })) changes.emplace_back(OntologyAssertion{subject, key, OntologyValue::text(value)});
        };
        if (textValue(existing, "society:entitlement").empty()) addOnce("society:entitlement", defaultEntitlement);
        addOnce("society:contentRevisionHistory", contentRevision);
        // The intake batch is backed by the persisted ObjectStore work session.
        // It is a correlation ID, not a general-purpose job execution guarantee.
        if (!file.sessionKey.empty()) addOnce("society:jobId", "society:intake:" + file.sessionKey);
        if (const auto it = context.work.attributes.find("jobId"); it != context.work.attributes.end() && !it->second.empty())
            addOnce("society:jobId", it->second);
        // No-op membership checks do not need a new session or graph revision.
        if (changes.size() == 2 && graph->ontologyClass(FileRepository::fileClass)
            && !graph->queryFiles({FileRepository::fileClass, true, {{"society:original", OntologyValue::resource(original)}}}, {}, 1).files.empty()) {
            ensureEntitlement(file.key, entitlement);
            resourceSchemaChecked = true;
            return;
        }
        for (std::size_t offset = 0; offset < changes.size(); offset += OntologyFileSystem::maximumBatchChanges) {
            const auto end = std::min(changes.size(), offset + OntologyFileSystem::maximumBatchChanges);
            apply({changes.begin() + offset, changes.begin() + end});
        }
        ensureEntitlement(file.key, entitlement);
        resourceSchemaChecked = true;
    }
    void assignRelation(const std::string &logical, const ResourceRelation &relation, bool replica) {
        const auto encoded = encodeRelation(relation);
        Operation operation(*this);
        check(); (void)path(logical);
        const auto file = store->lookupPath(logical);
        if (!file || file->deleted) fail("resource is not registered");
        const auto subject = OntologyResource::file(file->key);
        const auto existing = statements(*graph, subject);
        if (textValue(existing, "society:resourceId").empty()) fail("resource projection is pending");
        const char *idKey = replica ? "society:replicaId" : "society:publicationId";
        const char *recordKey = replica ? "society:replicaRecord" : "society:publicationRecord";
        std::vector<OntologyChange> changes;
        bool hasId = false, hasRecord = false; std::size_t count = 0;
        for (const auto &old : existing) {
            const auto *value = std::get_if<std::string>(&old.value.data);
            if (!value) continue;
            if (old.propertyKey == idKey && *value == relation.id) hasId = true;
            if (old.propertyKey != recordKey) continue;
            ++count;
            const auto previous = decodeRelation(*value);
            if (previous.id != relation.id) continue;
            if (*value == encoded) hasRecord = true;
            else changes.emplace_back(OntologyAssertion{subject, recordKey, old.value, false});
        }
        if (!hasId && count >= 128) fail("resource relation limit exceeded");
        if (!hasId) changes.emplace_back(OntologyAssertion{subject, idKey, OntologyValue::text(relation.id)});
        if (!hasRecord) changes.emplace_back(OntologyAssertion{subject, recordKey, OntologyValue::text(encoded)});
        if (!changes.empty()) apply(changes);
    }
    void assignAttribute(const std::string &logical, const std::string &key, const std::string &value) {
        const auto encoded = encodeAttribute(key, value);
        Operation operation(*this);
        check(); (void)path(logical);
        const auto file = store->lookupPath(logical);
        if (!file || file->deleted) fail("resource is not registered");
        const auto subject = OntologyResource::file(file->key);
        const auto existing = statements(*graph, subject);
        if (textValue(existing, "society:resourceId").empty()) fail("resource projection is pending");
        std::vector<OntologyChange> changes; std::size_t count = 0; bool present = false, same = false;
        for (const auto &old : existing) {
            if (old.propertyKey != "society:attribute") continue;
            const auto *item = std::get_if<std::string>(&old.value.data);
            if (!item) fail("invalid stored resource attribute type");
            ++count;
            if (decodeAttribute(*item).first != key) continue;
            present = true;
            if (*item == encoded) same = true;
            else changes.emplace_back(OntologyAssertion{subject, "society:attribute", old.value, false});
        }
        if (!present && count >= 128) fail("resource attribute limit exceeded");
        if (!same) changes.emplace_back(OntologyAssertion{subject, "society:attribute", OntologyValue::text(encoded)});
        if (!changes.empty()) apply(changes);
    }
};
FileRepository::FileRepository(fs::path root, std::string container, std::vector<FileRepositorySection> sections,
    FileRepositoryContext context, Access access, std::function<bool()> available)
    : FileRepository(std::move(root), std::move(container), std::move(sections), std::move(context),
                     access, std::move(available), Intent::Interactive) {}
FileRepository::FileRepository(fs::path root, std::string container, std::vector<FileRepositorySection> sections,
    FileRepositoryContext context, Access access, std::function<bool()> available, Intent intent) : d(std::make_unique<Impl>()) {
    if (!root.is_absolute() || sections.empty()) fail("absolute root and sections required");
    d->root = std::move(root); d->sections = std::move(sections); d->context = std::move(context); d->access = access; d->available = std::move(available);
    std::set<std::string> keys;
    for (const auto &part : d->sections)
        if (part.key.empty() || part.key.find('/') != std::string::npos || !visible(pathFromText(part.key))
            || !part.directory.is_absolute() || !below(part.directory, d->root) || !keys.insert(part.key).second) fail("invalid repository section");
    if (container.empty() || container.size() > 4096 || container.find('\0') != std::string::npos) fail("invalid container identity");
    d->check(); const auto state = d->root / ".society-file-provider";
    if (access != Access::ReadOnly && !fs::exists(state)) iiFileProvider::native::createDirectory(state);
    if (!fs::is_directory(state) || fs::canonical(state) != state) fail("private storage root is redirected or unavailable");
    d->directory = packagePath(d->root);
    // The ObjectStore creates its database exclusively and rejects a partially
    // initialized package. Coordinate that first creation across all writers
    // without placing a sentinel inside the initially empty package.
    std::unique_ptr<TemporaryLease> initialization;
    if (access != Access::ReadOnly) {
        const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(30);
        do {
            auto candidate=std::make_unique<TemporaryLease>(state,TemporaryLease::Mode::TryExclusive);
            if (candidate->locked()) { initialization=std::move(candidate); break; }
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        } while (std::chrono::steady_clock::now()<until);
        if (!initialization) fail("file repository initialization is busy");
    }
    if (!fs::exists(d->directory)) {
        if (hasUnmigratedProvider(state))
            fail("legacy file history requires an offline provider-layout migration");
        if (access != Access::ReadOnly) iiFileProvider::native::createDirectory(d->directory);
    }
    if (!fs::is_directory(d->directory) || fs::canonical(d->directory) != d->directory)
        fail("private repository redirected or unavailable");
    std::unique_ptr<TemporaryLease> openingIntent;
    const auto prepareCoordination = [&] {
        const auto operations = d->directory / "operations";
        if (!fs::exists(operations)) iiFileProvider::native::createDirectory(operations);
        if (!fs::is_directory(operations) || fs::canonical(operations) != operations) fail("operation directory is redirected");
        const auto foreground = d->directory / "foreground";
        if (!fs::exists(foreground)) iiFileProvider::native::createDirectory(foreground);
        if (!fs::is_directory(foreground) || fs::canonical(foreground) != foreground) fail("foreground directory is redirected");
        const auto intake = d->directory / "intake";
        if (!fs::exists(intake)) iiFileProvider::native::createDirectory(intake);
        if (!fs::is_directory(intake) || fs::canonical(intake) != intake) fail("intake directory is redirected");
        const auto jobs = d->directory / "jobs";
        if (!fs::exists(jobs)) iiFileProvider::native::createDirectory(jobs);
        if (!fs::is_directory(jobs) || fs::canonical(jobs) != jobs) fail("job priority directory is redirected");
        if (intent != Intent::Background)
            openingIntent = std::make_unique<TemporaryLease>(
                intent == Intent::Interactive ? foreground : jobs, TemporaryLease::Mode::Shared);
    };
    // A new ObjectStore deliberately refuses a nonempty unknown package. Do
    // not create coordination directories until it has initialized the empty
    // package. For an existing store, announce intent before opening SQLite.
    const bool existingStore = fs::exists(d->directory / "objects.sqlite3");
    if (existingStore) initialization.reset();
    if (access != Access::ReadOnly && existingStore) prepareCoordination();
    // Announce user intent before opening SQLite: its initialization can wait
    // on a background transaction before the caller reaches an operation.
    d->store = std::make_unique<ObjectStore>(d->directory, std::move(container), access == Access::ReadOnly ? access : Access::Create);
    initialization.reset();
    if (access != Access::ReadOnly && !existingStore) prepareCoordination();
    d->graph = std::make_unique<OntologyFileSystem>(*d->store);
}
FileRepository::~FileRepository() { try { endSession(); } catch (...) {} }
fs::path FileRepository::classificationDirectory(const fs::path &root, const std::string &section) {
    if (!root.is_absolute() || root.lexically_normal() != root || section.empty() || section.size() > 128
        || !std::ranges::all_of(section, [](unsigned char c) {
            return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
        })) fail("invalid classification storage owner");
    return root / ".society-runtime" / "classifications" / section;
}
fs::path FileRepository::packagePath(const fs::path &root) {
    return root / ".society-file-provider" / "store";
}
fs::path FileRepository::packagePath(const fs::path &root, const std::string &) {
    return packagePath(root);
}
bool FileRepository::requiresLegacyMigration(const fs::path &root) {
    if (!root.is_absolute() || root.lexically_normal()!=root || !fs::is_directory(root) || fs::canonical(root)!=root)
        fail("provider root is redirected or unavailable");
    const auto state=root/".society-file-provider";
    std::error_code error;const auto status=fs::symlink_status(state,error);
    if (error==std::errc::no_such_file_or_directory || (!error && !fs::exists(status) && !fs::is_symlink(status))) return false;
    if (error) fail(error.message());
    if (fs::is_symlink(status) || !fs::is_directory(status) || fs::canonical(state)!=state)
        fail("provider storage root is redirected");
    const auto fixed=packagePath(root);
    error.clear();const auto fixedStatus=fs::symlink_status(fixed,error);
    if (error && error!=std::errc::no_such_file_or_directory) fail(error.message());
    if (fs::exists(fixedStatus) || fs::is_symlink(fixedStatus)) {
        if (fs::is_symlink(fixedStatus) || !fs::is_directory(fixedStatus) || fs::canonical(fixed)!=fixed)
            fail("fixed provider directory is redirected");
    }
    const auto database=fixed/"objects.sqlite3";
    error.clear();const auto current=fs::symlink_status(database,error);
    if (error && error!=std::errc::no_such_file_or_directory) fail(error.message());
    if (fs::exists(current) || fs::is_symlink(current)) {
        if (fs::is_symlink(current) || !fs::is_regular_file(current)) fail("fixed provider database is redirected");
        return false;
    }
    return hasUnmigratedProvider(state);
}
void FileRepository::migrateLegacyPackage(const fs::path &root,const fs::path &legacy,
                                           const std::string &container) {
    if (!root.is_absolute() || root.lexically_normal()!=root || !fs::is_directory(root) || fs::canonical(root)!=root)
        fail("migration requires a direct, absolute container root");
    const auto state=root/".society-file-provider";
    if (!fs::is_directory(state) || fs::is_symlink(fs::symlink_status(state)) || fs::canonical(state)!=state)
        fail("provider directory is unavailable or redirected");
    if (!legacy.is_absolute() || legacy.lexically_normal()!=legacy || legacy.parent_path()!=state)
        fail("legacy package must be a direct provider child");
    const auto name=text(legacy.filename());
    if (name.size()!=64 || !std::ranges::all_of(name,[](unsigned char c) {
        return (c>='0' && c<='9') || (c>='a' && c<='f');
    })) fail("unrecognized legacy provider package");
    if (!fs::is_directory(legacy) || fs::is_symlink(fs::symlink_status(legacy)) || fs::canonical(legacy)!=legacy)
        fail("legacy provider package is unavailable or redirected");
    const auto operations=legacy/"operations";
    if (!fs::is_directory(operations) || fs::is_symlink(fs::symlink_status(operations)) || fs::canonical(operations)!=operations)
        fail("legacy provider operation lease is unavailable");
    TemporaryLease rootLease(state,TemporaryLease::Mode::TryExclusive);
    if (!rootLease.locked()) fail("provider initialization is active");
    auto operationLease=std::make_unique<TemporaryLease>(operations,TemporaryLease::Mode::TryExclusive);
    if (!operationLease->locked()) fail("legacy repository is in use");
    auto stagingLease=std::make_unique<TemporaryLease>(legacy,TemporaryLease::Mode::TryExclusive);
    if (!stagingLease->locked()) fail("legacy repository staging is in use");
    const auto target=packagePath(root);
    std::error_code error;
    const auto targetStatus=fs::symlink_status(target,error);
    if (error && error!=std::errc::no_such_file_or_directory) fail(error.message());
    if (fs::exists(targetStatus) || fs::is_symlink(targetStatus)) fail("fixed provider package already exists");
    // Immutable SQLite verification does not open the old DB for writing or
    // silently ignore a pending WAL. The connection closes before the move.
    verifyLegacyObjectStore(legacy,container);
    prepareLegacyReadSidecars(legacy,container);
    requireEmptyLegacyJournals(legacy/"objects.sqlite3");
#ifdef _WIN32
    // Windows lease handles pin directory names. Offline clients are required,
    // so release those handles only after all cooperative work has quiesced.
    stagingLease.reset(); operationLease.reset();
#endif
    if (!fs::is_directory(legacy) || fs::is_symlink(fs::symlink_status(legacy)) || fs::canonical(legacy)!=legacy)
        fail("legacy provider package changed during migration");
    requireEmptyLegacyJournals(legacy/"objects.sqlite3");
    if (const auto moved=detail::moveDirectoryExclusive(legacy,target))
        fail("cannot move legacy provider package: "+moved.message());
}
void FileRepository::withExclusiveOperation(const std::function<void()> &work, std::stop_token stop) {
    if (!work) fail("repository operation callback is required");
    if (stop.stop_requested()) fail("repository operation cancelled");
    Impl::Operation operation(*d, stop);
    d->check();
    if (stop.stop_requested()) fail("repository operation cancelled");
    work();
}
bool FileRepository::tryBackgroundOperation(const std::function<void(std::stop_token)> &work, std::stop_token stop) {
    return cooperativeOperation(work, stop, false);
}
bool FileRepository::tryUserJobOperation(const std::function<void(std::stop_token)> &work, std::stop_token stop) {
    return cooperativeOperation(work, stop, true);
}
bool FileRepository::cooperativeOperation(const std::function<void(std::stop_token)> &work, std::stop_token stop, bool userJob) {
    if (!work || d->background || d->lockDepth) fail("invalid background operation");
    if (d->access == Access::ReadOnly) fail("read-only repository");
    if (stop.stop_requested()) fail("background operation cancelled");
    std::unique_ptr<TemporaryLease> jobIntent;
    if (userJob) jobIntent = std::make_unique<TemporaryLease>(d->directory / "jobs", TemporaryLease::Mode::Shared);
    std::vector<fs::path> priority{d->directory / "foreground"};
    if (!userJob) priority.push_back(d->directory / "jobs");
    BackgroundGate gate(std::move(priority), stop);
    const auto token = gate.next();
    struct BackgroundScope {
        bool &value;
        explicit BackgroundScope(bool &flag) : value(flag) { value = true; }
        ~BackgroundScope() { value = false; }
    } scope(d->background);
    try {
        Impl::Operation operation(*d, token);
        d->check();
        if (token.stop_requested()) {
            if (stop.stop_requested()) fail("background operation cancelled");
            return false;
        }
        work(token);
    } catch (...) {
        if (!stop.stop_requested() && token.stop_requested() && gate.interrupted()) return false;
        throw;
    }
    if (stop.stop_requested()) fail("background operation cancelled");
    return !token.stop_requested();
}
ObjectRecord FileRepository::observe(const std::string &logical, const std::optional<FileMetadata> &metadata, std::stop_token stop) {
    if (d->access == Access::ReadOnly) fail("read-only repository");
    // A metadata observation yields to an interactive edit. Callers that
    // already own an operation retain their existing coordination boundary.
    if (!d->background && !d->lockDepth) {
        ObjectRecord result;
        while (!stop.stop_requested()) {
            if (tryUserJobOperation([&](std::stop_token token) { result = observe(logical, metadata, token); }, stop))
                return result;
        }
        fail("file observation cancelled");
    }
    if (inProjectPackage(pathFromText(logical).parent_path())) fail("project package internals are not separate file records");
    Impl::Operation operation(*d, stop);
    d->check(); if (stop.stop_requested()) fail("reconciliation cancelled");
    const auto native = d->path(logical); const auto [part, relative] = d->split(logical);
    if (const auto owner=directoryMetadata(d->root); owner && owner->contains(text(native.lexically_relative(d->root))))
        fail("the file is owned by the directory metadata index");
    const auto tree = FileTree(part->directory).entry(pathFromText(relative));
    if (!tree || tree.value->kind != FileTree::Kind::File) fail("choose a resident regular file");
    const auto identity = ObjectSource::inspect(native);
    auto current = d->store->lookupPath(logical);
    if (!current) fail("file payload capture is disabled; use directory metadata observation");
    if (current->sourceStamp.empty() || current->sourceStamp != identity.stamp)
        fail("the resident file changed; its historical payload is preserved without a new snapshot");
    auto &catalog = d->catalog(part->key);
    const auto classification = catalog.registerFile(relative, metadata);
    if (!classification.metadataWritten) fail(classification.metadataError);
    auto original = d->store->original(current->key);
    if (original.metadata.annotations != classification.file.metadata) {
        original.record = d->store->reviseMetadata(original.record.key, classification.file.metadata, original.record.version, d->begin());
        original.metadata.annotations = classification.file.metadata;
    }
    d->project(*current, original, classification.file.metadata, classification.file.key);
    d->check(); return *current;
}
void FileRepository::captureTree(const std::string &logical, std::stop_token stop) {
    (void)logical; (void)stop;
    fail("directory payload capture is disabled; observe selected metadata instead");
}
FileReconciliation FileRepository::reconcile(std::stop_token stop) {
    if (d->background || d->lockDepth) fail("reconciliation cannot be nested in an operation");
    d->check(); FileReconciliation result;
    // The mirror and synchronizer can request intake independently. Only one
    // pass per container runs at a time; waiting never owns the writer lease.
    std::unique_ptr<TemporaryLease> intake;
    while (!stop.stop_requested()) {
        auto candidate = std::make_unique<TemporaryLease>(d->directory / "intake", TemporaryLease::Mode::TryExclusive);
        if (candidate->locked()) { intake = std::move(candidate); break; }
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    if (!intake) fail("reconciliation cancelled");
    BackgroundGate gate({d->directory / "foreground", d->directory / "jobs"}, stop);
    struct BackgroundScope {
        bool &value;
        explicit BackgroundScope(bool &flag) : value(flag) { value = true; }
        ~BackgroundScope() { value = false; }
    } scope(d->background);
    const auto perform = [&](const auto &work) {
        for (;;) {
            const auto token = gate.next();
            try {
                work(token);
                if (!token.stop_requested()) return;
            } catch (...) {
                if (stop.stop_requested()) fail("reconciliation cancelled");
                if (!token.stop_requested() || !gate.interrupted()) throw;
            }
            if (stop.stop_requested()) fail("reconciliation cancelled");
            if (!gate.interrupted()) fail("background operation interrupted");
        }
    };
    auto directoryOwner=directoryMetadata(d->root);
    for (const auto &part : d->sections) {
        for (fs::recursive_directory_iterator it(part.directory), end; it != end; ++it) {
            if (stop.stop_requested()) fail("reconciliation cancelled");
            if (it->is_directory() && it->path().extension() == ".iiproject") { it.disable_recursion_pending(); continue; }
            if (!visible(it->path().lexically_relative(part.directory)) || it->is_symlink()) { if (it->is_directory()) it.disable_recursion_pending(); continue; }
            if (!it->is_regular_file()) continue;
            if (++result.files > 250000) fail("inventory exceeds 250000 files");
            if (!directoryOwner) directoryOwner=directoryMetadata(d->root);
            if (directoryOwner && directoryOwner->contains(text(it->path().lexically_relative(d->root)))) continue;
            // A new file belongs to the lazy directory-metadata path. Do not
            // create a legacy catalog merely because discovery encountered it.
            std::error_code catalogError;
            const auto catalogStatus=fs::symlink_status(part.directory/".iisacc-file-provider"/"catalog.sqlite3",catalogError);
            if(catalogError && catalogError!=std::errc::no_such_file_or_directory)fail(catalogError.message());
            if(!fs::exists(catalogStatus) && !fs::is_symlink(catalogStatus))continue;
            if(fs::is_symlink(catalogStatus) || !fs::is_regular_file(catalogStatus))fail("legacy catalog is redirected");
            const auto relative = text(it->path().lexically_relative(part.directory));
            const auto path = part.key + '/' + relative;
            auto extension = text(it->path().extension());
            std::ranges::transform(extension, extension.begin(), [](unsigned char c) { return char(std::tolower(c)); });
            const bool deletedModel = part.key == "deleted" &&
                (extension == ".safetensors" || extension == ".safetensor" || extension == ".gguf" || extension == ".iildmodel");
            const auto verifyClassification = [&] {
                auto &catalog = d->catalog(part.key);
                const auto asset = d->path(path);
                auto adjacent = asset; adjacent += ".iisacc.json";
                for (const auto &document : std::array{catalog.metadataPath(relative), adjacent}) {
                    const auto suppliedText = FileCatalog::classificationDocumentAt(asset, document);
                    if (suppliedText.empty()) continue;
                    const auto supplied = ii::json::parse(suppliedText);
                    if (!supplied) fail("classification is invalid for " + path);
                    const auto key = supplied->find("fileKey");
                    if (!key) fail("classification owner is missing for " + path);
                    const auto ownerKey = key->get().get<std::string>();
                    if (!ownerKey) fail("classification owner is invalid for " + path);
                    const auto owner = catalog.lookup(ownerKey->get());
                    if (!owner || !catalog.matchesIdentity(ownerKey->get(), relative))
                        fail("classification owner cannot be verified for " + path);
                    const auto expected = ii::json::parse(catalog.metadataDocument(ownerKey->get()));
                    if (!expected) fail("catalog classification is invalid for " + path);
                    for (const auto name : {"fileKey", "revision", "metadata", "collections"}) {
                        const auto actualValue = supplied->find(name), expectedValue = expected->find(name);
                        if (!actualValue || !expectedValue || actualValue->get() != expectedValue->get())
                            fail("classification differs from its catalog owner for " + path);
                    }
                }
            };
            perform([&](std::stop_token token) {
                // A foreground rename can remove this candidate while intake
                // yields. Its destination is discovered by a later pass.
                if (!fs::is_regular_file(d->path(path))) return;
                Impl::Operation operation(*d, token);
                d->check();
                if (token.stop_requested()) fail("reconciliation cancelled");
                auto &catalog = d->catalog(part.key);
                auto previous = catalog.lookupPath(relative);
                if (!previous) previous=catalog.lookupIdentity(relative);
                verifyClassification();
                if (!previous) return;
                if (previous && !catalog.matchesIdentity(previous->key, relative))
                    fail("catalog identity conflict; resolve the existing entry before indexing");
                const auto registration = catalog.registerFile(relative);
                if (!registration.metadataWritten) fail(registration.metadataError);
                // A catalog identity can reconnect a previously recorded file
                // after a native move. Move its existing journal only: routine
                // discovery never captures the file's current payload.
                auto current = d->store->lookupPath(path);
                if (!current && d->graph->property("society:catalogKey")) {
                    std::vector<OntologyCondition> conditions{{"society:catalogKey", OntologyValue::text(registration.file.key)}};
                    if (!deletedModel) conditions.push_back({"society:section", OntologyValue::text(part.key)});
                    const auto legacy = d->graph->queryFiles({fileClass, true, conditions}, {}, 2);
                    if (legacy.files.size() > 1) fail("ambiguous catalog identity");
                    if (!legacy.files.empty() && legacy.files.front().path != path) {
                        const auto old = legacy.files.front();
                        if (fs::exists(d->path(old.path))) fail("working file identity is already resident");
                        current = d->store->move(old.key, path, old.version, d->begin());
                    }
                }
                if (current) {
                    // Existing recorded identities still receive classification
                    // updates. Metadata revisions reuse the already stored
                    // blocks and never ingest the resident file's new bytes.
                    auto original = d->store->original(current->key);
                    if (original.metadata.annotations != registration.file.metadata) {
                        original.record = d->store->reviseMetadata(original.record.key, registration.file.metadata,
                                                                   original.record.version, d->begin());
                        original.metadata.annotations = registration.file.metadata;
                    }
                    d->project(*current, original, registration.file.metadata, registration.file.key);
                }
                if (!previous || previous->revision != registration.file.revision) ++result.changed;
            });
        }
    }
    // A failed/cancelled/partial scan never reaches deletion reconciliation.
    d->check(); std::int64_t cursor = 0;
    for (;;) {
        const auto page = d->store->index(cursor, 1024);
        if (page.empty()) break;
        for (const auto &file : page) {
            cursor = file.indexKey; if (file.path.starts_with(".originals/")) continue;
            if (stop.stop_requested()) fail("reconciliation cancelled");
            const auto native = d->path(file.path); std::error_code ec;
            const auto status = fs::symlink_status(native, ec);
            if (ec && ec != std::errc::no_such_file_or_directory) fail(ec.message());
            if (!fs::exists(status)) {
                // The file may be in the middle of a native move. Serialize
                // against its index update and recheck both the record and
                // filesystem after acquiring the same cooperative lease.
                perform([&](std::stop_token token) {
                    Impl::Operation operation(*d, token);
                    d->check();
                    if (token.stop_requested()) fail("reconciliation cancelled");
                    const auto current = d->store->lookup(file.key);
                    if (!current || current->deleted || current->path != file.path || current->version != file.version) return;
                    ec.clear();
                    const auto currentStatus = fs::symlink_status(d->path(current->path), ec);
                    if (ec && ec != std::errc::no_such_file_or_directory) fail(ec.message());
                    if (!fs::exists(currentStatus)) { d->store->erase(current->key, current->version, d->begin()); ++result.deleted; }
                });
            }
        }
    }
    return result;
}
void FileRepository::relocated(const std::string &from, const std::string &to, bool observeContent) {
    Impl::Operation operation(*d);
    d->check(); (void)d->path(from); (void)d->path(to); std::int64_t after = 0;
    for (;;) {
        const auto page = d->store->index(after, 1024); if (page.empty()) break;
        for (const auto &file : page) {
            after = file.indexKey; if (!selected(file.path, from)) continue;
            const auto destination = to + file.path.substr(from.size());
            const auto native = d->path(destination);
            if (!fs::is_regular_file(native) || fs::exists(d->path(file.path))) fail("move is not complete");
            const auto original = d->store->original(file.key);
            const auto previous = original.metadata.annotations;
            const auto [oldSection, oldRelative] = d->split(file.path);
            const auto [newSection, newRelative] = d->split(destination);
            if (!observeContent) {
                const auto moved = d->store->move(file.key, destination, file.version, d->begin());
                const auto oldCatalog = d->catalog(oldSection->key).lookupPath(oldRelative);
                d->project(moved, original, previous, oldCatalog ? oldCatalog->key : file.key);
                continue;
            }
            auto &destinationCatalog = d->catalog(newSection->key);
            const bool hasClassification = fs::exists(destinationCatalog.metadataPath(newRelative))
                || fs::exists(pathFromText(text(native) + ".iisacc.json"));
            const auto registered = destinationCatalog.registerFile(newRelative,
                oldSection->key == newSection->key || !hasClassification
                    ? std::optional<FileMetadata>(previous) : std::nullopt);
            if (!registered.metadataWritten) fail(registered.metadataError);
            const auto stamp = ObjectSource::inspect(native);
            d->store->move(file.key, destination, file.version, d->begin(), {{}, stamp.stamp});
            observe(destination, oldSection->key == newSection->key ? std::optional<FileMetadata>(previous) : std::nullopt);
        }
    }
}
void FileRepository::removed(const std::string &path) {
    Impl::Operation operation(*d);
    d->check(); (void)d->path(path); std::int64_t after = 0;
    for (;;) {
        const auto page = d->store->index(after, 1024); if (page.empty()) break;
        for (const auto &file : page) {
            after = file.indexKey; if (!selected(file.path, path)) continue;
            if (fs::exists(d->path(file.path))) fail("refusing to tombstone an existing file");
            d->store->erase(file.key, file.version, d->begin());
        }
    }
}
std::vector<FilePurgeGuard> FileRepository::prepareFinalDeletion(const std::string &path) {
    Impl::Operation operation(*d);d->check();(void)d->path(path);
    if(d->access==Access::ReadOnly)fail("read-only repository");
    std::vector<FilePurgeGuard> guards;std::int64_t after=0;
    for(;;) {
        const auto page=d->store->index(after,1024);if(page.empty())break;
        for(const auto &entry:page) {
            after=entry.indexKey;if(!selected(entry.path,path))continue;
            const auto native=d->path(entry.path);
            const auto status=fs::symlink_status(native);
            if(fs::is_symlink(status) || !fs::is_regular_file(status))
                fail("legacy file identity cannot be verified before final deletion");
            const auto [section,relative]=d->split(entry.path);
            auto &owner=d->catalog(section->key);
            const auto classification=owner.lookupPath(relative);
            if(!classification || !owner.matchesIdentity(classification->key,relative))
                fail("legacy classification owner cannot be verified before final deletion");
            const auto values=statements(*d->graph,OntologyResource::file(entry.key));
            if(textValue(values,"society:catalogKey")!=classification->key)
                fail("legacy object and classification owner disagree");
            // A saved query is another user's object, not a disposable part
            // of the selected file. Check it while the native file is intact.
            const auto rawKey=d->store->original(entry.key).record.key;
            std::string directoryCursor;
            for (;;) {
                const auto directories=d->graph->directories({},directoryCursor,256);
                for (const auto &directory:directories) {
                    for (const auto &condition:directory.query.conditions) if (condition.equals) {
                        const auto *target=std::get_if<OntologyResource>(&condition.equals->data);
                        if (target && target->kind==OntologyResourceKind::File &&
                            (target->key==entry.key || target->key==rawKey))
                            fail("a saved semantic directory still references the file");
                    }
                    directoryCursor=directory.path;
                }
                if (directories.size()<256) break;
            }
            FilePurgeGuard guard;
            guard.path=entry.path;guard.key=entry.key;guard.version=entry.version;guard.catalogKey=classification->key;
            for(const auto &part:d->sections) {
                if(!fs::exists(part.directory/".iisacc-file-provider"/"catalog.sqlite3"))continue;
                auto &catalog=d->catalog(part.key);
                if(const auto found=catalog.lookup(guard.catalogKey))
                    guard.catalogs.push_back({part.key,found->key,found->revision});
            }
            const auto entitlementPath=d->entitlementPath(entry.key);
            std::error_code error;const auto entitlementStatus=fs::symlink_status(entitlementPath,error);
            if(error && error!=std::errc::no_such_file_or_directory)fail(error.message());
            if(fs::exists(entitlementStatus) || fs::is_symlink(entitlementStatus)) {
                if(fs::is_symlink(entitlementStatus) || !fs::is_regular_file(entitlementStatus) ||
                   fs::canonical(entitlementPath)!=entitlementPath)fail("legacy entitlement is redirected");
                guard.entitlement=iiFileProvider::native::File::read(entitlementPath,65536);
                if(guard.entitlement!=textValue(values,"society:entitlement"))
                    fail("legacy entitlement differs from its indexed owner");
                guard.hasEntitlement=true;
            }
            guards.push_back(std::move(guard));
        }
    }
    return guards;
}
void FileRepository::finalizeDeletion(const std::vector<FilePurgeGuard> &guards) {
    Impl::Operation operation(*d);d->check();
    if(d->access==Access::ReadOnly)fail("read-only repository");
    // Validate every selected object and catalog again before purging any one.
    for(const auto &guard:guards) {
        std::error_code pathError;const auto status=fs::symlink_status(d->path(guard.path),pathError);
        if(pathError && pathError!=std::errc::no_such_file_or_directory)fail(pathError.message());
        if(fs::exists(status) || fs::is_symlink(status))fail("refusing to purge a resident or redirected file");
        const auto current=d->store->lookup(guard.key);
        if(!current || current->deleted || current->path!=guard.path || current->version!=guard.version ||
           !d->store->validate(guard.key,guard.version,false))fail("legacy object changed before final deletion");
        const auto values=statements(*d->graph,OntologyResource::file(guard.key));
        if(textValue(values,"society:catalogKey")!=guard.catalogKey)fail("legacy classification changed before final deletion");
        for(const auto &item:guard.catalogs) {
            const auto found=d->catalog(item.section).lookup(item.key);
            if(!found || found->revision!=item.revision)fail("legacy catalog changed before final deletion");
        }
        const auto entitlementPath=d->entitlementPath(guard.key);
        std::error_code error;const auto entitlementStatus=fs::symlink_status(entitlementPath,error);
        if(error && error!=std::errc::no_such_file_or_directory)fail(error.message());
        if(guard.hasEntitlement) {
            if(fs::is_symlink(entitlementStatus) || !fs::is_regular_file(entitlementStatus) || fs::canonical(entitlementPath)!=entitlementPath ||
               iiFileProvider::native::File::read(entitlementPath,65536)!=guard.entitlement)
                fail("legacy entitlement changed before final deletion");
        } else if(fs::exists(entitlementStatus) || fs::is_symlink(entitlementStatus)) fail("an unexpected entitlement appeared before final deletion");
    }
    for(const auto &guard:guards) {
        const auto tombstone=d->store->erase(guard.key,guard.version,d->begin());
        d->store->purgeDocument(guard.key,tombstone.version);
        for(const auto &item:guard.catalogs)d->catalog(item.section).forget(item.key,item.revision);
        if(guard.hasEntitlement && !iiFileProvider::native::File::remove(d->entitlementPath(guard.key)))
            fail("selected legacy entitlement could not be removed");
    }
}
std::optional<ObjectRecord> FileRepository::lookup(const std::string &path) const { d->check(); (void)d->split(path); return d->store->lookupPath(path); }
bool FileRepository::ownsResidentFile(const std::string &path) const {
    d->check();const auto [section,relative]=d->split(path);
    const auto record=d->store->lookupPath(path);
    if (!record || record->deleted || !fs::exists(section->directory/".iisacc-file-provider/catalog.sqlite3")) return false;
    auto &catalog=d->catalog(section->key);
    const auto classified=catalog.lookupPath(relative);
    if (!classified || !catalog.matchesIdentity(classified->key,relative)) return false;
    const auto values=statements(*d->graph,OntologyResource::file(record->key));
    return textValue(values,"society:catalogKey")==classified->key;
}
std::optional<ResourceRecord> FileRepository::resource(const std::string &path) const {
    const auto file = lookup(path);
    if (!file || file->deleted) return {};
    const auto existing = statements(*d->graph, OntologyResource::file(file->key));
    ResourceRecord result;
    result.id = textValue(existing, "society:resourceId");
    if (result.id.empty()) return {};
    result.containerId = textValue(existing, "society:containerId");
    result.contentRevision = textValue(existing, "society:contentRevision");
    result.location = textValue(existing, "society:location");
    result.localLocator = d->path(path);
    result.entitlementJson = textValue(existing, "society:entitlement");
    result.entitlementFile = d->entitlementPath(file->key);
    result.entitlementFileStatus = "unavailable";
    try {
        const auto folder = result.entitlementFile.parent_path();
        std::error_code ec;
        const auto folderState = fs::symlink_status(folder, ec);
        if (ec == std::errc::no_such_file_or_directory || (!ec && !fs::exists(folderState))) result.entitlementFileStatus = "missing";
        else if (!ec && fs::is_directory(folderState) && !fs::is_symlink(folderState) && fs::canonical(folder) == folder) {
            ec.clear(); const auto fileState = fs::symlink_status(result.entitlementFile, ec);
            if (ec == std::errc::no_such_file_or_directory || (!ec && !fs::exists(fileState))) result.entitlementFileStatus = "missing";
            else if (!ec && fs::is_regular_file(fileState) && !fs::is_symlink(fileState) && fs::canonical(result.entitlementFile) == result.entitlementFile)
                result.entitlementFileStatus = iiFileProvider::native::File::read(result.entitlementFile, 65536) == result.entitlementJson ? "ready" : "conflict";
        }
    } catch (...) { result.entitlementFileStatus = "unavailable"; }
    result.hashes.emplace("sha256", textValue(existing, "society:contentSha256"));
    result.hashes.emplace("original.sha256", textValue(existing, "society:originalSha256"));
    result.hashes.emplace("entitlement.sha256", textValue(existing, "society:entitlementSha256"));
    result.hashes.emplace("record.validation", textValue(existing, "society:recordValidation"));
    for (const auto &item : existing) {
        const auto *value = std::get_if<std::string>(&item.value.data);
        if (!value) continue;
        if (item.propertyKey == "society:jobId") result.jobIds.push_back(*value);
        else if (item.propertyKey == "society:contentRevisionHistory") result.contentRevisionHistory.push_back(*value);
        else if (item.propertyKey == "society:replicaRecord") result.replicas.push_back(decodeRelation(*value));
        else if (item.propertyKey == "society:publicationRecord") result.publications.push_back(decodeRelation(*value));
        else if (item.propertyKey == "society:attribute") {
            auto [key, data] = decodeAttribute(*value);
            if (!result.attributes.emplace(std::move(key), std::move(data)).second) fail("duplicate stored resource attribute");
        }
    }
    return result;
}
void FileRepository::setEntitlement(const std::string &path, const std::string &json) {
    validateEntitlement(json);
    Impl::Operation operation(*d);
    d->check(); (void)d->path(path);
    const auto file = d->store->lookupPath(path);
    if (!file || file->deleted) fail("resource is not registered");
    const auto subject = OntologyResource::file(file->key);
    const auto existing = statements(*d->graph, subject);
    if (textValue(existing, "society:resourceId").empty()) fail("resource projection is pending");
    const auto previous = textValue(existing, "society:entitlement");
    if (previous.empty()) fail("resource entitlement is unavailable");
    d->ensureEntitlement(file->key, previous);
    std::vector<OntologyChange> changes;
    const auto digest = iiFileProvider::native::sha256(json);
    bool hasDocument = false, hasDigest = false;
    for (const auto &old : existing) {
        if (old.propertyKey == "society:entitlement") {
            if (old.value == OntologyValue::text(json)) hasDocument = true;
            else changes.emplace_back(OntologyAssertion{subject, old.propertyKey, old.value, false});
        } else if (old.propertyKey == "society:entitlementSha256") {
            if (old.value == OntologyValue::text(digest)) hasDigest = true;
            else changes.emplace_back(OntologyAssertion{subject, old.propertyKey, old.value, false});
        }
    }
    if (!hasDocument) changes.emplace_back(OntologyAssertion{subject, "society:entitlement", OntologyValue::text(json)});
    if (!hasDigest) changes.emplace_back(OntologyAssertion{subject, "society:entitlementSha256", OntologyValue::text(digest)});
    if (changes.empty()) return;
    const auto destination = d->entitlementPath(file->key);
    if (previous != json) iiFileProvider::native::File::update(destination, previous, json);
    try { d->apply(changes); }
    catch (...) {
        try { if (previous != json) iiFileProvider::native::File::update(destination, json, previous); }
        catch (...) { fail("entitlement index update failed and the JSON requires reconciliation"); }
        throw;
    }
}
void FileRepository::exportEntitlement(const std::string &path, const fs::path &destination) const {
    const auto record = resource(path);
    if (!record || record->entitlementJson.empty()) fail("resource entitlement is unavailable");
    if (destination.extension() != ".json") fail("entitlement export must use a .json destination");
    iiFileProvider::native::AtomicSave output;
    output.open(destination);
    if (output.device().write(record->entitlementJson.data(), std::int64_t(record->entitlementJson.size())) != std::int64_t(record->entitlementJson.size()))
        fail("cannot write entitlement JSON");
    const auto result = output.commit(false);
    if (!result.succeeded) fail("cannot publish entitlement JSON: " + result.message);
}
void FileRepository::setReplica(const std::string &path, const ResourceRelation &relation) { d->assignRelation(path, relation, true); }
void FileRepository::setPublication(const std::string &path, const ResourceRelation &relation) { d->assignRelation(path, relation, false); }
void FileRepository::setResourceAttribute(const std::string &path, const std::string &key, const std::string &value) {
    d->assignAttribute(path, key, value);
}
OntologyPage FileRepository::findResourceAttribute(const std::string &key, const std::string &value,
    const OntologyCursor &cursor, std::size_t limit) const {
    d->check();
    const auto term = encodeAttribute(key, value);
    if (!limit || limit > 1024) fail("resource search limit must be 1 to 1024");
    if (!d->graph->property("society:attribute")) {
        if (cursor.revision || cursor.fileSequence || cursor.afterIndexKey || !cursor.fingerprint.empty())
            fail("resource search cursor is no longer valid");
        return {};
    }
    auto page = d->graph->queryFiles({fileClass, true, {{"society:attribute", OntologyValue::text(term)}}}, cursor, limit);
    std::erase_if(page.files, [&](const auto &entry) {
        try {
            const auto [section, relative] = d->split(entry.path);
            const auto file = FileTree(section->directory).entry(pathFromText(relative));
            const auto current = d->store->lookupPath(entry.path);
            if (!file || file.value->kind != FileTree::Kind::File || !current || current->key != entry.key) return true;
            // The same pathname may now name a different native object. Do not
            // attach the former object's attributes to the new path occupant.
            auto &catalog = d->catalog(section->key);
            const auto classified = catalog.lookupPath(relative);
            return !classified || !catalog.matchesIdentity(classified->key, relative);
        } catch (...) { return true; }
    });
    return page;
}
RawEnvelope FileRepository::original(const std::string &key) const { d->check(); return d->store->original(key); }
FilePage FileRepository::search(const std::string &section, const FileFilter &filter, const std::optional<FileCursor> &cursor, std::size_t limit) const {
    if (d->access == Access::ReadOnly && !fs::exists(d->section(section).directory / ".iisacc-file-provider/catalog.sqlite3")) { d->check(); return {}; }
    d->check(); auto &catalog = d->catalog(section); auto page = catalog.search(filter, cursor, limit);
    std::erase_if(page.files, [&](const auto &row) {
        try {
            const auto path = section + '/' + row.path;
            // Results are observations, not pinned handles: recheck that the
            // catalog's physical identity still occupies the recorded path.
            return !fs::is_regular_file(d->path(path)) ||
                   !catalog.matchesIdentity(row.key, row.path);
        } catch (...) { return true; }
    });
    d->check(); return page;
}
ObjectStore &FileRepository::objects() { d->check(); return *d->store; }
OntologyFileSystem &FileRepository::ontology() { d->check(); return *d->graph; }
const std::string &FileRepository::sessionKey() { return d->begin(); }
void FileRepository::endSession() { if (d && d->store && !d->session.empty()) { d->store->endSession(d->session); d->session.clear(); } }
}
