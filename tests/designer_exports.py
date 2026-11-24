"""Verify that the checked-in workbench matches an installed Designer export."""

import filecmp
import subprocess
import sys
import tempfile
from pathlib import Path


def files(directory):
    return {path.relative_to(directory) for path in directory.rglob("*") if path.is_file()}


def main():
    designer, design_path = sys.argv[1:]
    design = Path(design_path)
    expected = design / "generated"
    with tempfile.TemporaryDirectory(prefix="plainroot-ide-exports-") as temporary:
        actual = Path(temporary) / "generated"
        subprocess.run([designer, "--export-application", design / "workbench.json", actual],
                       check=True)
        expected_files = files(expected)
        actual_files = files(actual)
        # The application maintains a separate gettext catalog in po/.
        messages = Path("messages.pot")
        if messages not in expected_files:
            actual_files.discard(messages)
        differences = expected_files ^ actual_files
        differences.update(path for path in expected_files & actual_files
                           if not filecmp.cmp(expected / path, actual / path, shallow=False))
        for path in sorted(differences):
            print(f"Stale Designer export: {path}", file=sys.stderr)
        return bool(differences)


if __name__ == "__main__":
    sys.exit(main())
