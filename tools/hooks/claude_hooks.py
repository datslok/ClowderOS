"""Checks Claude Code runs around Claude's tool calls, so CLAUDE.md's hard rules a script can check are checked.

Registered in .claude/settings.json; how each works: docs/architecture/hooks.md; tested by
tools/hooks/test_claude_hooks.py.
Usage: python -I tools/hooks/claude_hooks.py <check>, with the hook event as JSON on stdin.
Exit code 2 shows stderr to Claude (before a call it also blocks the call).
"""

import json
import os
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]

# The format check's notion of our C files and where clang-format is: one home for each (CLAUDE.md rule 10).
sys.path.insert(0, str(REPO_ROOT / "tools"))
from format_check import clang_format, wants_format  # noqa: E402


# Shows the reason to Claude and stops the hook with exit code 2.
def block(reason):
    print(reason, file=sys.stderr)
    sys.exit(2)


# The format hook (PostToolUse, Edit and Write): formats a just-written C file in place with the repo's
# .clang-format. A failure is shown to Claude (exit 2 after the tool ran), so an unformatted file is never silent.
def check_format(event):
    path = Path(event.get("tool_input", {}).get("file_path", ""))
    # The project's root, not the event's cwd: that is the shell's folder after a cd.
    root = Path(os.environ.get("CLAUDE_PROJECT_DIR") or REPO_ROOT)
    if not path.is_file() or not wants_format(path, root):
        return
    program = clang_format()
    if program is None:
        block(f"clang-format was not found, so {path.name} is not formatted: install it with MSYS2 (pacman).")
    result = subprocess.run([program, "-i", f"--style=file:{root / '.clang-format'}", str(path)], capture_output=True,
                            text=True)
    if result.returncode != 0:
        block(f"clang-format failed on {path.name}: {result.stderr.strip()}")


CHECKS = {"format": check_format}


# The hook event Claude Code writes on stdin. utf-8-sig: a PowerShell pipe puts a byte-order mark first.
def read_event(stream):
    return json.loads(stream.read().decode("utf-8-sig") or "{}")


if __name__ == "__main__":
    CHECKS[sys.argv[1]](read_event(sys.stdin.buffer))
