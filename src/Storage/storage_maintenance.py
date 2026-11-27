"""Python access to identity-checked native Society storage maintenance."""

import json
from pathlib import Path
import subprocess


class StorageMaintenanceError(RuntimeError):
    """The native maintenance tool rejected or could not complete an operation."""


class StorageMaintenance:
    """Use the native tool so Python observes the same lease and identity rules."""

    def __init__(self, tool: str | Path = "iiSocietyContainerMaintenanceTool"):
        """Select the installed tool or an explicitly supplied executable."""
        self.tool = str(tool)

    def cleanup_provider_snapshots(self, root: str | Path, identifier: str) -> dict:
        """Remove only abandoned provider snapshots and return the native report.

        The native operation validates the container identity, rejects redirected
        paths, and preserves busy or unknown workspaces and committed history.
        """
        try:
            result = subprocess.run(
                [self.tool, "--root", str(root), "--identifier", identifier,
                 "--once", "--provider-snapshots-only"],
                check=False, text=True, encoding="utf-8",
                stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            )
        except OSError as error:
            raise StorageMaintenanceError(str(error)) from error
        try:
            report = json.loads(result.stdout)
            if not isinstance(report, dict) or not isinstance(report.get("errors"), list):
                raise ValueError("Expected a native maintenance report")
        except (ValueError, TypeError) as error:
            raise StorageMaintenanceError(result.stderr.strip() or "Invalid native maintenance report") from error
        if result.returncode or report["errors"]:
            raise StorageMaintenanceError("; ".join(map(str, report["errors"])) or result.stderr.strip()
                                          or "Native maintenance failed")
        return report
