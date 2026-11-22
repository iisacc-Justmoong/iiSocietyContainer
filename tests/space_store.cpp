#include <iiSocietyContainer>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
namespace fs = std::filesystem;
using namespace iiSocietyContainer;
static void require(bool ok, const char *s) {
    if (!ok)
        throw std::runtime_error(s);
}
int main(int argc, char **argv) {
    try {
        require(argc == 2, "fixture required");
        auto root = fs::canonical(argv[1]) / "Space-test.societycontainer";
        fs::create_directories(root);
        std::ofstream(root / ".society-drive.json")
            << R"({"type":"SocietyDrive","schemaVersion":1,"identifier":"11111111-2222-4333-8444-555555555555"})";
        auto db = SpaceStore::open(root);
        require(bool(db), "open");
        require(fs::exists(root / "Space" / "spaces.sqlite3"), "space database");
        require(bool(db->createSession({"s1", "First", "Explore", "active"})), "session");
        require(!db->createSession({"s1", "duplicate", "", "active"}), "duplicate session");
        require(bool(db->createAgent({"agent", "s1", "iisaccson", "exploring"})), "agent");
        require(bool(db->updateAgent({"agent", "s1", "iisaccson", "waiting"})), "agent status");
        require(bool(db->createSession({"s2", "Second", "", "active"})), "second session");
        SpaceIdea a{"a", "s1", "Lantern reefs", "one", "reference", "unverified", 1},
            b{"b", "s1", "Observatory", "two", "agent", "estimated", 1},
            other{"other", "s2", "Other", "", "", "", 1};
        require(bool(db->createIdea(a)) && bool(db->createIdea(b)) && bool(db->createIdea(other)),
                "ideas");
        require(!db->createConnection({"bad", "s1", "a", "other", "derived", ""}),
                "cross-session relation rejected");
        require(bool(db->recordActivity({"activity", "s1", "agent", "a", "suggested",
                                         "Used saved reference", "2026-11-21T00:00:00Z"})),
                "activity");
        require(!db->recordActivity(
                    {"wrong", "s2", "agent", "other", "suggested", "", "2026-11-21T00:00:00Z"}),
                "cross session agent rejected");
        require(
            bool(db->createConnection({"edge", "s1", "a", "b", "related", "visual similarity"})),
            "relation");
        require(bool(db->createArtifact({"art", "s1", "a", "resource-1", "rev-1", "reference"})),
                "artifact");
        a.title = "New name";
        require(bool(db->updateIdea(a, 1)), "edit");
        require(db->ideaRevisions("s1", "a")->size() == 2, "idea history retained");
        require(!db->updateIdea(a, 1), "stale revision rejected");
        SpaceIdea merged{"merged", "s1", "Reef observatory", "merged", "agent", "unverified", 1};
        require(!db->mergeIdeas(merged, "a", "other", "m1", "m2"), "foreign merge rejected");
        require(db->graph("s1")->ideas.size() == 2, "failed merge atomic");
        require(bool(db->mergeIdeas(merged, "a", "b", "m1", "m2")), "merge");
        auto graph = db->graph("s1");
        require(graph && graph->ideas.size() == 3 && graph->connections.size() == 3 &&
                    graph->artifacts.size() == 1 && graph->agents.size() == 1 &&
                    graph->agents.front().status == "waiting" && graph->activities.size() == 1,
                "graph complete");
        require(graph->ideas.front().id == "a" && graph->ideas.front().revision == 2,
                "stable id and revision");
        require(!db->removeAgent("s1", "agent"), "agent activity protected");
        require(!db->removeIdea("s1", "a"), "referenced source protected");
        require(!db->removeSession("s1"), "nonempty session protected");
        require(bool(db->removeArtifact("s1", "art")), "remove artifact reference");
        require(db->graph("s1")->artifacts.empty(), "artifact reference removed");
        require(bool(db->updateSession({"s2", "Renamed", "Goal", "paused"})), "update session");
        require(!db->removeSession("s2"), "session protects ideas");
        require(bool(db->removeIdea("s2", "other")) && bool(db->removeSession("s2")),
                "remove empty session");
        auto reopened = SpaceStore::open(root);
        require(reopened && reopened->sessions()->size() == 1 &&
                    reopened->graph("s1")->ideas.size() == 3,
                "reopen persisted");
#ifndef _WIN32
        fs::rename(root / "Space", root / "SpaceSaved");
        fs::create_directory_symlink(root / "SpaceSaved", root / "Space");
        require(!db->sessions(), "redirected Space rejected after open");
        fs::remove(root / "Space");
        fs::rename(root / "SpaceSaved", root / "Space");
#endif
        auto invalid = fs::canonical(argv[1]) / "invalid.societycontainer";
        fs::create_directories(invalid);
        std::ofstream(invalid / ".society-drive.json") << "{}";
        require(!SpaceStore::open(invalid), "invalid manifest rejected");
        require(!fs::exists(invalid / "Space"), "invalid container unchanged");
        auto conflict = fs::canonical(argv[1]) / "conflict.societycontainer";
        fs::create_directories(conflict / "Space");
        std::ofstream(conflict / ".society-drive.json")
            << R"({"type":"SocietyDrive","schemaVersion":1,"identifier":"11111111-2222-4333-8444-555555555555"})";
        std::ofstream(conflict / "Space/spaces.sqlite3") << "foreign";
        require(!SpaceStore::open(conflict), "foreign db rejected");
        std::cout << "Space store passed\n";
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
