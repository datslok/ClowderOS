"""Tests of tools/hooks/claude_hooks.py, the checks Claude Code runs around Claude's tool calls.

Run from the repo root: python -I tools/hooks/test_claude_hooks.py (docs/architecture/hooks.md)
"""

import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

HOOKS_FOLDER = Path(__file__).resolve().parent
sys.path.insert(0, str(HOOKS_FOLDER))

import claude_hooks  # noqa: E402

SCRIPT = HOOKS_FOLDER / "claude_hooks.py"
REPO_ROOT = HOOKS_FOLDER.parents[1]


# Runs the hook script as Claude Code does: the check's name as argument, the event as JSON on stdin, the project's
# root in CLAUDE_PROJECT_DIR when given.
def run_hook(check, event, project=None):
    environment = dict(os.environ, CLAUDE_PROJECT_DIR=str(project)) if project is not None else None
    return subprocess.run([sys.executable, "-I", str(SCRIPT), check], input=json.dumps(event), capture_output=True,
                          text=True, encoding="utf-8", timeout=60, env=environment)


class ReadingTheEvent(unittest.TestCase):
    # PowerShell pipes put a byte-order mark before the JSON; a hook that crashed on it would let every call through.
    def test_byte_order_mark_is_skipped(self):
        event = {"tool_name": "Write", "tool_input": {"file_path": "a.c"}}
        stream = io.BytesIO(b"\xef\xbb\xbf" + json.dumps(event).encode("utf-8"))
        self.assertEqual(claude_hooks.read_event(stream), event)


class Formatting(unittest.TestCase):
    # Which files are ours to format is tested with the format check (tools/test_format_check.py).

    # A small project holding the repo's .clang-format and one file at `path` with `text`; returns (root, file).
    def project(self, path, text):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        root = Path(folder.name)
        shutil.copy(REPO_ROOT / ".clang-format", root / ".clang-format")
        file = root / path
        file.parent.mkdir(parents=True, exist_ok=True)
        file.write_bytes(text)
        return root, file

    # The hook formats a written file with the project's .clang-format, the project found from CLAUDE_PROJECT_DIR,
    # not from the shell's folder (a cd into src leaves the shell there). Braces go on, the star by the name.
    def test_format_hook(self):
        for path in ["src/init/a.c", "src/init/a.h"]:
            root, source = self.project(path, b"int f(char* a){if(a) return 1; return 2;}\n")
            event = {"tool_name": "Write", "cwd": str(source.parent), "tool_input": {"file_path": str(source)}}
            result = run_hook("format", event, project=root)
            self.assertEqual((result.returncode, result.stderr), (0, ""), path)
            self.assertEqual(source.read_bytes(),
                             b"int f(char *a) {\n    if (a) {\n        return 1;\n    }\n    return 2;\n}\n", path)

    # Files not ours to format are left exactly as written.
    def test_other_files_are_untouched(self):
        text = b"int   answer=42 ;\n"
        root, source = self.project("external/lib/a.c", text)
        result = run_hook("format", {"tool_name": "Write", "tool_input": {"file_path": str(source)}}, project=root)
        self.assertEqual((result.returncode, source.read_bytes()), (0, text))


if __name__ == "__main__":
    # The report on stdout: PowerShell 5.1 wraps a program's stderr in error records, which clutter the suite's log.
    unittest.main(testRunner=unittest.TextTestRunner(stream=sys.stdout, verbosity=1))
