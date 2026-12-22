#pragma once
#include "iiSocietyContainerExport.h"
#include <OntologyFileSystem.h>
#include <cstdint>
#include <functional>
#include <map>
#include <stop_token>
#include <vector>

namespace iiSocietyContainer {
struct FileRepositorySection { std::string key; std::filesystem::path directory; };
struct FileRepositoryContext {
    iiFileProvider::ObjectAuthor author;
    std::string device, description = "Society file operation";
    iiFileProvider::ObjectSessionContext work;
};
struct FileReconciliation { std::size_t files = 0, changed = 0, deleted = 0; };

/// One exact legacy catalog revision selected for final deletion.
struct FilePurgeCatalogGuard { std::string section, key; std::uint64_t revision = 0; };
/// Verified legacy ownership and revisions captured while a Deleted item exists.
struct FilePurgeGuard {
    std::string path, key, catalogKey, entitlement;
    std::uint64_t version = 0;
    bool hasEntitlement = false;
    std::vector<FilePurgeCatalogGuard> catalogs;
};

// A declared association, not proof that a remote copy or publication exists.
// Revision identifies the exact observed content revision the caller pinned.
struct ResourceRelation { std::string id, revision, locator; };
struct ResourceRecord {
    std::string id, containerId, contentRevision, location, entitlementJson;
    std::filesystem::path localLocator;
    std::filesystem::path entitlementFile;
    std::string entitlementFileStatus; // ready, missing, conflict or unavailable
    std::map<std::string, std::string> hashes;
    std::map<std::string, std::string> attributes;
    std::vector<std::string> jobIds, contentRevisionHistory;
    std::vector<ResourceRelation> replicas, publications;
};

/// Native file ownership index. Public files stay ordinary files; newly
/// observed file contents are never archived by this drive facade. Existing
/// legacy originals remain available only until an explicit safe migration.
/// Blocking worker-thread API. One owner per thread; independent owners use WAL.
class IISOCIETY_FILETREE_EXPORT FileRepository final {
public:
    using Access = iiFileProvider::ObjectStore::Access;
    enum class Intent { Interactive, UserJob, Background };
    FileRepository(std::filesystem::path root, std::string container,
        std::vector<FileRepositorySection> sections, FileRepositoryContext context = {},
        Access access = Access::ReadWrite, std::function<bool()> available = {});
    FileRepository(std::filesystem::path root, std::string container,
        std::vector<FileRepositorySection> sections, FileRepositoryContext context,
        Access access, std::function<bool()> available, Intent intent);
    ~FileRepository();
    FileRepository(const FileRepository &) = delete;
    FileRepository &operator=(const FileRepository &) = delete;

    /// Serializes a native filesystem mutation with cooperative repository
    /// writers. Calls on this facade may be nested inside the callback. Stop
    /// cancels lock acquisition; once entered, the callback owns completion.
    /// This is not a rollback transaction: callers must retain or repair any
    /// native changes if their callback fails or the process is interrupted.
    void withExclusiveOperation(const std::function<void()> &work, std::stop_token stop = {});

    /// Run rollback-safe background work under the repository lease. A waiting
    /// foreground operation requests cancellation through the supplied token;
    /// false means the work yielded and may be retried. The callback must honor
    /// cancellation and must not publish partial filesystem mutations.
    bool tryBackgroundOperation(const std::function<void(std::stop_token)> &work,
                                std::stop_token stop = {});
    /// A user-requested long operation preempts maintenance, but yields to a
    /// foreground edit. Cancellation and partial-publication rules are the same
    /// as for tryBackgroundOperation.
    bool tryUserJobOperation(const std::function<void(std::stop_token)> &work,
                             std::stop_token stop = {});

    /// Update the metadata of an unchanged, previously recorded object. New
    /// files and changed native bytes are rejected without capturing a payload;
    /// use the directory metadata index for new observations instead.
    iiFileProvider::ObjectRecord observe(const std::string &path,
        const std::optional<iiFileProvider::FileMetadata> &metadata = {}, std::stop_token stop = {});
    /// Refresh resident-file catalog metadata without capturing file contents.
    /// Previously recorded histories are retained; missing paths are reconciled
    /// only after a complete scan. It never captures current file bytes.
    FileReconciliation reconcile(std::stop_token stop = {});
    /// Legacy payload capture is disabled; this method reports that boundary.
    void captureTree(const std::string &path, std::stop_token stop = {});
    /// Called after a successful native move; preserves object/ontology identity.
    void relocated(const std::string &from, const std::string &to, bool observeContent = false);
    /// Only absent native paths become tombstones; retained bytes remain readable.
    void removed(const std::string &path);
    /// Verify the selected resident legacy objects and associated catalog and
    /// entitlement revisions before a user-requested final deletion.
    [[nodiscard]] std::vector<FilePurgeGuard> prepareFinalDeletion(const std::string &path);
    /// Purge exactly those guarded objects after their native paths disappear.
    /// A conflicting revision fails without selecting other historical objects.
    void finalizeDeletion(const std::vector<FilePurgeGuard> &guards);
    std::optional<iiFileProvider::ObjectRecord> lookup(const std::string &path) const;
    /// Verify that an existing history, catalog owner and resident file's native
    /// identity still agree, without reading or copying its contents.
    [[nodiscard]] bool ownsResidentFile(const std::string &path) const;
    // A last-observed resource projection. Unregistered/legacy files return
    // nullopt until intake projects their facts. It never authorizes access.
    std::optional<ResourceRecord> resource(const std::string &path) const;
    void setEntitlement(const std::string &path, const std::string &json);
    // Exports the stored JSON through iiFileProvider; destination must be a new
    // .json file. The source document remains in the object metadata store.
    void exportEntitlement(const std::string &path, const std::filesystem::path &destination) const;
    void setReplica(const std::string &path, const ResourceRelation &relation);
    void setPublication(const std::string &path, const ResourceRelation &relation);
    void setResourceAttribute(const std::string &path, const std::string &key, const std::string &value);
    /// Search declared attributes only for recorded objects whose catalog
    /// identity still occupies the native path. Results are not pinned handles.
    iiFileProvider::OntologyPage findResourceAttribute(const std::string &key, const std::string &value,
        const iiFileProvider::OntologyCursor &cursor = {}, std::size_t limit = 256) const;
    iiFileProvider::RawEnvelope original(const std::string &documentKey) const;
    /// FTS/keyword/rating/color/collection search, confined to one section. Native
    /// files and physical identity are rechecked; stale catalog rows are omitted.
    /// Catalog-only files can be returned without an archived working object.
    /// A returned page may contain fewer than the requested count, while its
    /// cursor still points to subsequent catalog candidates.
    iiFileProvider::FilePage search(const std::string &section,
        const iiFileProvider::FileFilter &filter = {},
        const std::optional<iiFileProvider::FileCursor> &cursor = {}, std::size_t limit = 256) const;
    /// Read-only compatibility view of legacy object history. Even a writable
    /// repository never exposes an object-store writer through this method.
    iiFileProvider::ObjectStore &objects();
    iiFileProvider::OntologyFileSystem &ontology();
    const std::string &sessionKey(); // Lazy: read/no-op scans create no sessions.
    void endSession();
    /// Fixed package location within one container, independent of identity.
    static std::filesystem::path packagePath(const std::filesystem::path &root);
    /// Compatibility entry point for older consumers; container is ignored.
    static std::filesystem::path packagePath(const std::filesystem::path &root, const std::string &container);
    /// True when older provider history exists but no fixed-path database is
    /// available. Callers must not assign new ownership until offline migration.
    [[nodiscard]] static bool requiresLegacyMigration(const std::filesystem::path &root);
    /// Move one verified legacy provider package to the fixed path without
    /// copying or replacing files. All old clients must first be stopped;
    /// cooperative leases alone cannot detect an idle SQLite connection.
    static void migrateLegacyPackage(const std::filesystem::path &root,
        const std::filesystem::path &legacyPackage, const std::string &container);
    // Private classification documents are outside every public section.
    static std::filesystem::path classificationDirectory(const std::filesystem::path &root,
                                                         const std::string &section);
    static constexpr const char *fileClass = "society:File";
    static constexpr const char *rawClass = "society:Raw";
private:
    bool cooperativeOperation(const std::function<void(std::stop_token)> &work,
                              std::stop_token stop, bool userJob);
    class Impl;
    std::unique_ptr<Impl> d;
};
}
