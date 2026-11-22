#pragma once
#include <iiSocietyContainerExport.h>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>
#include <vector>
#include <utility>

namespace iiSocietyContainer {
/// A persistent exploration session, independent of any GUI or agent process.
struct SpaceSession final {
    std::string id, title, goal, status;
};
/// An idea with provenance and an explicitly unverified evaluation summary.
struct SpaceIdea final {
    std::string id, sessionId, title, content, provenance, evaluation;
    std::int64_t revision = 1;
};
/// A directed, typed relationship between two ideas in the same session.
struct SpaceConnection final {
    std::string id, sessionId, fromId, toId, relation, evidence;
};
/// A reference to an immutable resource revision, not a copy of its contents.
struct SpaceArtifact final {
    std::string id, sessionId, ideaId, resourceId, revisionId, title;
};
/// A session-scoped agent identity and its current activity state.
struct SpaceAgent final {
    std::string id, sessionId, name, status;
};
/// A recorded agent action and user-readable rationale, optionally linked to an idea.
struct SpaceActivity final {
    std::string id, sessionId, agentId, ideaId, kind, summary, recordedAt;
};
/// A complete persisted snapshot of one session's ideas, links and artifacts.
struct SpaceGraph final {
    SpaceSession session;
    std::vector<SpaceIdea> ideas;
    std::vector<SpaceConnection> connections;
    std::vector<SpaceArtifact> artifacts;
    std::vector<SpaceAgent> agents;
    std::vector<SpaceActivity> activities;
};

/// Qt-free owner of Space data in a validated Society container.
/// Each operation opens its own SQLite connection; no GUI lifetime is involved.
class IISOCIETY_FILETREE_EXPORT SpaceStore final {
  public:
    template <class T> using Result = std::expected<T, std::string>;
    /// Prepare Space/ on a canonical existing container root; reject redirects and foreign
    /// databases.
    [[nodiscard]] static Result<SpaceStore> open(const std::filesystem::path &containerRoot);
    /// Return the on-disk database path, without changing data.
    [[nodiscard]] const std::filesystem::path &databasePath() const noexcept { return database_; }
    /// Insert a unique session; duplicate identifiers are errors.
    [[nodiscard]] Result<void> createSession(const SpaceSession &session) const;
    /// Update a session without replacing its identifier or graph.
    [[nodiscard]] Result<void> updateSession(const SpaceSession &session) const;
    /// Remove an empty session; nonempty graphs are protected by foreign keys.
    [[nodiscard]] Result<void> removeSession(const std::string &sessionId) const;
    /// List persisted sessions in stable ID order.
    [[nodiscard]] Result<std::vector<SpaceSession>> sessions() const;
    /// Read one consistent graph snapshot; an unknown session is an error.
    [[nodiscard]] Result<SpaceGraph> graph(const std::string &sessionId) const;
    /// Register an agent within its session.
    [[nodiscard]] Result<void> createAgent(const SpaceAgent &agent) const;
    /// Update the status and display name of an existing agent.
    [[nodiscard]] Result<void> updateAgent(const SpaceAgent &agent) const;
    /// Remove an agent only after its activity records are explicitly removed.
    [[nodiscard]] Result<void> removeAgent(const std::string &sessionId,
                                           const std::string &agentId) const;
    /// Record a session-scoped agent action, optionally connected to an idea.
    [[nodiscard]] Result<void> recordActivity(const SpaceActivity &activity) const;
    /// Remove one activity record scoped to its session.
    [[nodiscard]] Result<void> removeActivity(const std::string &sessionId,
                                              const std::string &activityId) const;
    /// Read all preserved content revisions of an idea, oldest first.
    [[nodiscard]] Result<std::vector<SpaceIdea>> ideaRevisions(const std::string &sessionId,
                                                               const std::string &ideaId) const;
    /// Insert an idea under an existing session.
    [[nodiscard]] Result<void> createIdea(const SpaceIdea &idea) const;
    /// Update an idea only if the stored revision matches expectedRevision.
    [[nodiscard]] Result<void> updateIdea(const SpaceIdea &idea,
                                          std::int64_t expectedRevision) const;
    /// Remove an idea only when no connection or artifact references it.
    [[nodiscard]] Result<void> removeIdea(const std::string &sessionId,
                                          const std::string &ideaId) const;
    /// Insert a relation between existing nodes in the same session.
    [[nodiscard]] Result<void> createConnection(const SpaceConnection &connection) const;
    /// Remove a connection scoped to its session.
    [[nodiscard]] Result<void> removeConnection(const std::string &sessionId,
                                                const std::string &connectionId) const;
    /// Insert a resource revision reference for an existing idea in the same session.
    [[nodiscard]] Result<void> createArtifact(const SpaceArtifact &artifact) const;
    /// Remove an artifact reference without deleting the underlying resource.
    [[nodiscard]] Result<void> removeArtifact(const std::string &sessionId,
                                              const std::string &artifactId) const;
    /// Atomically create a merged idea and two provenance links, retaining both sources.
    [[nodiscard]] Result<void> mergeIdeas(const SpaceIdea &result, const std::string &leftId,
                                          const std::string &rightId,
                                          const std::string &leftConnectionId,
                                          const std::string &rightConnectionId) const;

  private:
    explicit SpaceStore(std::filesystem::path database) : database_(std::move(database)) {}
    std::filesystem::path database_;
};
} // namespace iiSocietyContainer
