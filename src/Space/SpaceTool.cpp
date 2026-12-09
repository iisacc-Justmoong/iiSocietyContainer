#include "SpaceStore.h"
#include <cstdio>
#include <iostream>
#include <stdexcept>
#include <string_view>
using namespace iiSocietyContainer;
namespace {
/// Serialize a single UTF-8 JSON string without treating user text as syntax.
std::string quote(std::string_view s) {
    std::string o = "\"";
    char b[7];
    for (unsigned char c : s) {
        switch (c) {
        case '"':
            o += "\\\"";
            break;
        case '\\':
            o += "\\\\";
            break;
        case '\n':
            o += "\\n";
            break;
        case '\r':
            o += "\\r";
            break;
        case '\t':
            o += "\\t";
            break;
        default:
            if (c < 32) {
                std::snprintf(b, sizeof(b), "\\u%04x", c);
                o += b;
            } else
                o += char(c);
        }
    }
    return o + '"';
}
template <class T> T value(SpaceStore::Result<T> r) {
    if (!r)
        throw std::runtime_error(r.error());
    return std::move(*r);
}
void ok(SpaceStore::Result<void> r) {
    if (!r)
        throw std::runtime_error(r.error());
}
std::string session(const SpaceSession &s) {
    return "{\"id\":" + quote(s.id) + ",\"title\":" + quote(s.title) +
           ",\"goal\":" + quote(s.goal) + ",\"status\":" + quote(s.status) + "}";
}
std::string idea(const SpaceIdea &s) {
    return "{\"id\":" + quote(s.id) + ",\"session_id\":" + quote(s.sessionId) +
           ",\"title\":" + quote(s.title) + ",\"content\":" + quote(s.content) +
           ",\"provenance\":" + quote(s.provenance) + ",\"evaluation\":" + quote(s.evaluation) +
           ",\"revision\":" + std::to_string(s.revision) + "}";
}
template <class T, class F> std::string array(const std::vector<T> &xs, F f) {
    std::string out = "[";
    bool first = true;
    for (const auto &x : xs) {
        if (!first)
            out += ',';
        first = false;
        out += f(x);
    }
    return out + "]";
}
std::string graph(const SpaceGraph &x) {
    return "{\"session\":" + session(x.session) + ",\"ideas\":" + array(x.ideas, idea) +
           ",\"connections\":" +
           array(x.connections,
                 [](const SpaceConnection &c) {
                     return "{\"id\":" + quote(c.id) + ",\"session_id\":" + quote(c.sessionId) +
                            ",\"from_id\":" + quote(c.fromId) + ",\"to_id\":" + quote(c.toId) +
                            ",\"relation\":" + quote(c.relation) +
                            ",\"evidence\":" + quote(c.evidence) + "}";
                 }) +
           ",\"artifacts\":" +
           array(x.artifacts,
                 [](const SpaceArtifact &a) {
                     return "{\"id\":" + quote(a.id) + ",\"session_id\":" + quote(a.sessionId) +
                            ",\"idea_id\":" + quote(a.ideaId) +
                            ",\"resource_id\":" + quote(a.resourceId) +
                            ",\"revision_id\":" + quote(a.revisionId) +
                            ",\"title\":" + quote(a.title) + "}";
                 }) +
           ",\"agents\":" +
           array(x.agents,
                 [](const SpaceAgent &a) {
                     return "{\"id\":" + quote(a.id) + ",\"session_id\":" + quote(a.sessionId) +
                            ",\"name\":" + quote(a.name) + ",\"status\":" + quote(a.status) + "}";
                 }) +
           ",\"activities\":" +
           array(x.activities,
                 [](const SpaceActivity &a) {
                     return "{\"id\":" + quote(a.id) + ",\"session_id\":" + quote(a.sessionId) +
                            ",\"agent_id\":" + quote(a.agentId) +
                            ",\"idea_id\":" + quote(a.ideaId) + ",\"kind\":" + quote(a.kind) +
                            ",\"summary\":" + quote(a.summary) +
                            ",\"recorded_at\":" + quote(a.recordedAt) + "}";
                 }) +
           "}";
}
} // namespace
int main(int argc, char **argv) {
    try {
        if (argc < 3)
            throw std::runtime_error("usage: society-space ROOT COMMAND [ARG ...]");
        auto db = value(SpaceStore::open(argv[1]));
        std::string c = argv[2];
        if (c == "init" && argc == 3)
            std::cout << "{\"ok\":true}";
        else if (c == "sessions" && argc == 3)
            std::cout << array(value(db.sessions()), session);
        else if (c == "graph" && argc == 4)
            std::cout << graph(value(db.graph(argv[3])));
        else if (c == "create-session" && argc == 7) {
            ok(db.createSession({argv[3], argv[4], argv[5], argv[6]}));
            std::cout << "{\"ok\":true}";
        } else if (c == "update-session" && argc == 7) {
            ok(db.updateSession({argv[3], argv[4], argv[5], argv[6]}));
            std::cout << "{\"ok\":true}";
        } else if (c == "remove-session" && argc == 4) {
            ok(db.removeSession(argv[3]));
            std::cout << "{\"ok\":true}";
        } else if (c == "agent" && argc == 7) {
            ok(db.createAgent({argv[3], argv[4], argv[5], argv[6]}));
            std::cout << "{\"ok\":true}";
        } else if (c == "update-agent" && argc == 7) {
            ok(db.updateAgent({argv[3], argv[4], argv[5], argv[6]}));
            std::cout << "{\"ok\":true}";
        } else if (c == "remove-agent" && argc == 5) {
            ok(db.removeAgent(argv[3], argv[4]));
            std::cout << "{\"ok\":true}";
        } else if (c == "remove-activity" && argc == 5) {
            ok(db.removeActivity(argv[3], argv[4]));
            std::cout << "{\"ok\":true}";
        } else if (c == "activity" && argc == 10) {
            ok(db.recordActivity({argv[3], argv[4], argv[5], argv[6], argv[7], argv[8], argv[9]}));
            std::cout << "{\"ok\":true}";
        } else if (c == "revisions" && argc == 5)
            std::cout << array(value(db.ideaRevisions(argv[3], argv[4])), idea);
        else if (c == "create-idea" && argc == 9) {
            ok(db.createIdea({argv[3], argv[4], argv[5], argv[6], argv[7], argv[8], 1}));
            std::cout << "{\"ok\":true}";
        } else if (c == "update-idea" && argc == 10) {
            ok(db.updateIdea({argv[3], argv[4], argv[5], argv[6], argv[7], argv[8], 1},
                             std::stoll(argv[9])));
            std::cout << "{\"ok\":true}";
        } else if (c == "remove-idea" && argc == 5) {
            ok(db.removeIdea(argv[3], argv[4]));
            std::cout << "{\"ok\":true}";
        } else if (c == "connect" && argc == 9) {
            ok(db.createConnection({argv[3], argv[4], argv[5], argv[6], argv[7], argv[8]}));
            std::cout << "{\"ok\":true}";
        } else if (c == "remove-connection" && argc == 5) {
            ok(db.removeConnection(argv[3], argv[4]));
            std::cout << "{\"ok\":true}";
        } else if (c == "artifact" && argc == 9) {
            ok(db.createArtifact({argv[3], argv[4], argv[5], argv[6], argv[7], argv[8]}));
            std::cout << "{\"ok\":true}";
        } else if (c == "remove-artifact" && argc == 5) {
            ok(db.removeArtifact(argv[3], argv[4]));
            std::cout << "{\"ok\":true}";
        } else if (c == "merge" && argc == 13) {
            ok(db.mergeIdeas({argv[3], argv[4], argv[5], argv[6], argv[7], argv[8], 1}, argv[9],
                             argv[10], argv[11], argv[12]));
            std::cout << "{\"ok\":true}";
        } else
            throw std::runtime_error("Invalid Space command or argument count");
        std::cout << '\n';
        return 0;
    } catch (const std::exception &e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
