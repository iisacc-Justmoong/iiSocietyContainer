import json
import importlib.util
import select
import os
import signal
import subprocess
import sys
import tempfile
import time
from pathlib import Path

tool = Path(sys.argv[1]).resolve()
workspace = Path(__file__).resolve().parent.parent / "resources" / "test-workspaces"
workspace.mkdir(parents=True, exist_ok=True)
identifier = "ae1b5aa2-6219-45b5-b63a-70532d790027"
with tempfile.TemporaryDirectory(prefix="maintenance-cli-", suffix=".societycontainer", dir=workspace) as temporary:
    root = Path(temporary)
    (root / ".society-drive.json").write_text(json.dumps({
        "type": "SocietyDrive", "schemaVersion": 1, "identifier": identifier
    }), encoding="utf-8")
    command = [str(tool), "--root", str(root), "--identifier", identifier]
    empty = json.loads(subprocess.check_output(command + ["--once"]))
    assert empty == {"tempRemoved": 0, "logsRemoved": 0, "cacheRemoved": 0, "bytesRemoved": 0,
                     "skippedBusy": 0, "errors": []}
    assert len(list(root.iterdir())) == 1
    package = root / ".society-file-provider" / "store"
    orphan = package / "snapshot-42-1"
    orphan.mkdir(parents=True)
    (orphan / "payload").write_text("snapshot", encoding="utf-8")
    (root / ".society-write-other").write_text("keep", encoding="utf-8")
    scoped = json.loads(subprocess.check_output(command + ["--once", "--provider-snapshots-only"]))
    assert scoped["tempRemoved"] == 1 and scoped["bytesRemoved"] == 8 and not scoped["errors"]
    assert not orphan.exists() and (root / ".society-write-other").exists()
    module_path = Path(__file__).resolve().parent.parent / "src/Storage/storage_maintenance.py"
    spec = importlib.util.spec_from_file_location("storage_maintenance", module_path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    orphan = package / "snapshot-43-1"
    orphan.mkdir()
    (orphan / "payload").write_text("python", encoding="utf-8")
    api = module.StorageMaintenance(tool)
    py_report = api.cleanup_provider_snapshots(root, identifier)
    assert py_report["tempRemoved"] == 1 and py_report["bytesRemoved"] == 6
    assert not orphan.exists() and (root / ".society-write-other").exists()
    try:
        api.cleanup_provider_snapshots(root, "be1b5aa2-6219-45b5-b63a-70532d790027")
        raise AssertionError("Python API accepted a mismatched container identity")
    except module.StorageMaintenanceError:
        pass
    (root / ".society-write-other").unlink()
    (root / ".society-write-cli").write_text("test", encoding="utf-8")
    once = json.loads(subprocess.check_output(command + ["--once"]))
    assert once["tempRemoved"] == 1 and once["bytesRemoved"] == 4
    for invalid in (["--once", "--watch"], ["--watch", "--provider-snapshots-only"],
                    ["--once", "--provider-snapshots-only", "--provider-snapshots-only"],
                    ["--watch", "--interval-seconds", "0"],
                    ["--watch", "--interval-seconds", "300junk"]):
        assert subprocess.run(command + invalid, stdout=subprocess.PIPE,
                              stderr=subprocess.PIPE).returncode == 2
    rejected = subprocess.run([str(tool), "--root", str(root), "--identifier",
                               "be1b5aa2-6219-45b5-b63a-70532d790027", "--once"],
                              stdout=subprocess.PIPE)
    assert rejected.returncode == 1 and json.loads(rejected.stdout)["errors"]
    if sys.platform != "win32":
        # The first report cannot be delivered. A later maintenance cycle must
        # still run, and SIGTERM must be the caller's normal shutdown path.
        reader, writer = os.pipe()
        os.close(reader)
        try:
            detached = subprocess.Popen(command + ["--watch", "--interval-seconds", "1"],
                                        stdout=writer, restore_signals=True)
        finally:
            os.close(writer)
        try:
            for suffix in ("first", "later"):
                marker = root / (".society-write-" + suffix)
                marker.write_text("temporary", encoding="utf-8")
                deadline = time.monotonic() + 5
                while marker.exists() and detached.poll() is None and time.monotonic() < deadline:
                    time.sleep(0.025)
                assert not marker.exists() and detached.poll() is None, ("lost watcher", detached.returncode)
            detached.send_signal(signal.SIGTERM)
            assert detached.wait(timeout=3) == 0
        finally:
            if detached.poll() is None:
                detached.kill()
                detached.wait()
        process = subprocess.Popen(command + ["--watch", "--interval-seconds", "1"],
                                   stdout=subprocess.PIPE, text=True)
        try:
            assert select.select([process.stdout], [], [], 5)[0]
            assert not json.loads(process.stdout.readline())["errors"]
            (root / ".society-write-periodic").write_text("periodic", encoding="utf-8")
            assert select.select([process.stdout], [], [], 5)[0]
            periodic = json.loads(process.stdout.readline())
            assert periodic["tempRemoved"] == 1 and periodic["bytesRemoved"] == 8
            process.send_signal(signal.SIGTERM)
            assert process.wait(timeout=3) == 0
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()
print("CLI identity, arguments, empty-store, cleanup, watch, and shutdown passed")
