"""Check the native CLI and Python wrapper using an isolated provider fixture."""

import hashlib
import importlib.util
import json
from pathlib import Path
import sqlite3
import subprocess
import sys

tool = Path(sys.argv[1]).resolve()
workspace = Path(sys.argv[2]).resolve()
root = workspace / "drive.societycontainer"
root.mkdir()
created = subprocess.run([str(tool), "create", str(root)], check=True, text=True,
                         encoding="utf-8", capture_output=True)
identifier = json.loads(created.stdout)["identifier"]
provider = root / ".society-file-provider"
name = "a" * 64
legacy = provider / name
legacy.mkdir(parents=True)
(legacy / "operations").mkdir()
database = legacy / "objects.sqlite3"
with sqlite3.connect(database) as connection:
    connection.execute("PRAGMA application_id = 1397703242")
    connection.execute("PRAGMA user_version = 5")
    connection.execute("CREATE TABLE store(container_key TEXT NOT NULL)")
    connection.execute("INSERT INTO store VALUES(?)", (identifier,))
before = hashlib.sha256(database.read_bytes()).hexdigest()
(legacy / "companion").write_text("keep", encoding="utf-8")
(provider / "objects.sqlite3").write_text("older history", encoding="utf-8")

module_path = Path(__file__).resolve().parent.parent / "src/Storage/provider_layout.py"
spec = importlib.util.spec_from_file_location("provider_layout", module_path)
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)
client = module.ProviderLayout(tool)
try:
    client.migrate_legacy(root, name, offline=False)
    raise AssertionError("The wrapper accepted a live migration")
except module.ProviderLayoutError:
    pass
assert legacy.is_dir() and not (provider / "store").exists()
failed = subprocess.run([str(tool), "provider-migrate", str(root), "../outside", "--offline"],
                        check=False, text=True, encoding="utf-8", capture_output=True)
assert failed.returncode == 1 and legacy.is_dir()
result = client.migrate_legacy(root, name, offline=True)
assert result["migrated"] and Path(result["path"]) == provider / "store"
assert not legacy.exists() and (provider / "store/companion").read_text() == "keep"
assert (provider / "objects.sqlite3").read_text() == "older history"
assert hashlib.sha256((provider / "store/objects.sqlite3").read_bytes()).hexdigest() == before
print("CLI and Python provider migration preserve both histories")
