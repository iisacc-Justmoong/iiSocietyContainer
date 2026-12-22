"""Reject a FileTree binary that imports a foreign SQLite handle factory."""

import subprocess
import sys
from pathlib import Path


def verify(nm: str, library: Path) -> None:
    """Read undefined Mach-O symbols; a missing or unreadable binary fails."""
    if not library.is_file():
        raise ValueError(f"FileTree binary is missing: {library}")
    result = subprocess.run([nm, "-u", "-C", str(library)], check=True,
                            capture_output=True, text=True, timeout=60)
    if "iiFileProvider::native::openDatabase(" in result.stdout:
        raise ValueError("FileTree imports the provider's foreign SQLite connection factory")


if __name__ == "__main__":
    try:
        if len(sys.argv) != 3:
            raise ValueError("usage: check_inventory_sqlite_owner.py NM FILETREE_BINARY")
        verify(sys.argv[1], Path(sys.argv[2]))
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        print(error, file=sys.stderr)
        raise SystemExit(1)
    print("FileTree does not import the provider SQLite connection factory")
