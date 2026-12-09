"""Python client for the iiSocietyContainer Space management executable."""
from __future__ import annotations
import json
import subprocess
from pathlib import Path

class SpaceStore:
    """Invoke the native manager; SQLite ownership and validation stay in the SDK."""
    def __init__(self, root: str | Path, executable: str | Path = "society-space"):
        self.root, self.executable = str(root), str(executable)
        self._call("init")

    def _call(self, command: str, *args: object):
        """Run one native operation and return its JSON result or raise an error."""
        result = subprocess.run([self.executable, self.root, command, *(str(x) for x in args)],
                                text=True, capture_output=True, check=False)
        if result.returncode:
            raise RuntimeError(result.stderr.strip() or "Space operation failed")
        return json.loads(result.stdout)

    def sessions(self):
        """List persisted sessions in stable identifier order."""
        return self._call("sessions")
    def graph(self, session_id):
        """Read a consistent graph snapshot for a session."""
        return self._call("graph", session_id)
    def create_session(self, id, title, goal="", status="active"):
        """Create a session with the supplied stable identifier."""
        return self._call("create-session", id, title, goal, status)
    def update_session(self, id, title, goal="", status="active"):
        """Update session metadata without replacing its graph."""
        return self._call("update-session", id, title, goal, status)
    def remove_session(self, id):
        """Remove a session only after its graph has been emptied."""
        return self._call("remove-session", id)
    def create_agent(self, id, session_id, name, status):
        """Register a session-scoped agent."""
        return self._call("agent", id, session_id, name, status)
    def update_agent(self, id, session_id, name, status):
        """Update an agent name and current status."""
        return self._call("update-agent", id, session_id, name, status)
    def remove_agent(self, session_id, id):
        """Remove an agent when no activity refers to it."""
        return self._call("remove-agent", session_id, id)
    def remove_activity(self, session_id, id):
        """Remove a single session-scoped activity record."""
        return self._call("remove-activity", session_id, id)
    def record_activity(self, id, session_id, agent_id, idea_id, kind, summary, recorded_at):
        """Record an agent action and its optional idea association."""
        return self._call("activity", id, session_id, agent_id, idea_id, kind, summary, recorded_at)
    def idea_revisions(self, session_id, idea_id):
        """List preserved versions of an idea in revision order."""
        return self._call("revisions", session_id, idea_id)
    def create_idea(self, id, session_id, title, content="", provenance="", evaluation=""):
        """Create an idea with provenance and an evaluation summary."""
        return self._call("create-idea", id, session_id, title, content, provenance, evaluation)
    def update_idea(self, id, session_id, title, content, provenance, evaluation, expected_revision):
        """Update an idea if its stored revision matches the supplied base."""
        return self._call("update-idea", id, session_id, title, content, provenance, evaluation, expected_revision)
    def remove_idea(self, session_id, id):
        """Remove an idea only if no relations or artifacts refer to it."""
        return self._call("remove-idea", session_id, id)
    def connect(self, id, session_id, source, target, relation, evidence=""):
        """Create a directed relationship between ideas in one session."""
        return self._call("connect", id, session_id, source, target, relation, evidence)
    def remove_connection(self, session_id, id):
        """Remove one relation from its session."""
        return self._call("remove-connection", session_id, id)
    def add_artifact(self, id, session_id, idea_id, resource_id, revision_id, title=""):
        """Reference a resource and its specific content revision."""
        return self._call("artifact", id, session_id, idea_id, resource_id, revision_id, title)
    def remove_artifact(self, session_id, id):
        """Remove a reference without deleting the referenced resource."""
        return self._call("remove-artifact", session_id, id)
    def merge(self, id, session_id, title, content, provenance, evaluation, left, right, left_link, right_link):
        """Create a new merged idea and preserve links to both original ideas."""
        return self._call("merge", id, session_id, title, content, provenance, evaluation, left, right, left_link, right_link)
