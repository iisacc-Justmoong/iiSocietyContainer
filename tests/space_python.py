"""Exercise the installed-style Python client through the native Space tool."""
import importlib.util
from pathlib import Path
import sys

spec = importlib.util.spec_from_file_location("space_store", sys.argv[1])
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)
root = Path(sys.argv[3]).resolve() / "python.societycontainer"
root.mkdir()
(root / ".society-drive.json").write_text('{"type":"SocietyDrive","schemaVersion":1,"identifier":"11111111-2222-4333-8444-555555555555"}')
store = module.SpaceStore(root, sys.argv[2])
store.create_session("s", "Quotes \" and 한글", "Goal")
store.create_agent("agent", "s", "iisaccson", "exploring")
store.update_agent("agent", "s", "iisaccson", "waiting")
store.create_idea("a", "s", "First", "line\nnext", "agent")
store.create_idea("b", "s", "Second")
store.record_activity("event", "s", "agent", "a", "suggested", "reference", "2026-11-21T00:00:00Z")
store.update_idea("a", "s", "First revised", "line\nnext", "agent", "unverified", 1)
assert len(store.idea_revisions("s", "a")) == 2
store.merge("m", "s", "Merged", "content", "agent", "unverified", "a", "b", "e1", "e2")
graph = store.graph("s")
assert graph["session"]["title"] == 'Quotes " and 한글'
assert len(graph["ideas"]) == 3 and len(graph["connections"]) == 2
assert graph["agents"][0]["status"] == "waiting" and len(graph["activities"]) == 1
assert graph["ideas"][0]["content"] == "line\nnext"
try:
    store.create_session("s", "duplicate")
    raise AssertionError("duplicate session must fail")
except RuntimeError:
    pass
