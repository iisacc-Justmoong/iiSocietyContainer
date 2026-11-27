"""Python access to the native offline provider-layout migration."""

import json
from pathlib import Path
import subprocess


class ProviderLayoutError(RuntimeError):
    """The native migration refused or could not move a legacy package."""


class ProviderLayout:
    """Run the SDK's native migration instead of moving SQLite files in Python."""

    def __init__(self, tool: str | Path = "iiSocietyContainerDriveTool"):
        """Select an installed or explicitly supplied native drive tool."""
        self.tool = str(tool)

    def migrate_legacy(self, root: str | Path, legacy_name: str, *, offline: bool) -> dict:
        """Move one legacy package after all old clients have stopped.

        ``offline`` confirms the calling program has stopped all clients; the
        native cooperative leases cannot detect every idle SQLite connection.
        """
        if offline is not True:
            raise ProviderLayoutError("All older clients must be stopped before migration")
        try:
            result = subprocess.run([self.tool, "provider-migrate", str(root), legacy_name, "--offline"],
                                    check=False, text=True, encoding="utf-8",
                                    stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            report = json.loads(result.stdout)
        except (OSError, ValueError) as error:
            raise ProviderLayoutError(str(error)) from error
        if not isinstance(report, dict) or result.returncode or report.get("migrated") is not True:
            message = report.get("error") if isinstance(report, dict) else None
            raise ProviderLayoutError(str(message or result.stderr.strip() or "Native migration failed"))
        return report
