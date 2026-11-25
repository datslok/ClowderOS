# Claude Code hooks

Covers: `.claude/settings.json`, `tools/hooks/claude_hooks.py`, `tools/hooks/test_claude_hooks.py`

Checks Claude Code runs around Claude's tool calls, so the hard rules a script can check are checked, not just written down. One script holds them all, each a named check: `python -I tools/hooks/claude_hooks.py <check>`, the hook event as JSON on stdin. Exit code 2 shows the reason to Claude (before a call, it also blocks the call). The rest (forbidden flags, commits on `main`, slow runs, leftover QEMU) join it in phase 0's hooks step.

| Check | When | Does |
|---|---|---|
| `format` | After each Edit or Write | Formats the written file in place with `.clang-format` when it is ours to format (`wants_format`, from `docs/architecture/format-check.md`); a missing or failing `clang-format` is shown to Claude, never silent |

- **The project's root** comes from `CLAUDE_PROJECT_DIR`, not the event's `cwd`, which is the shell's folder after a `cd`.
- **A byte-order mark** before the JSON (PowerShell pipes add one) is skipped, so the hook never crashes on it.
- **Python:** Claude Code runs the hook with the `python` on Windows' `PATH`, not MSYS2's; the script uses only the standard library.
- **Cost:** one `clang-format` run on the one edited file, tens of milliseconds; nothing for other files.

## Tests

`tools/hooks/test_claude_hooks.py` runs the script as Claude Code does (argument, JSON on stdin, `CLAUDE_PROJECT_DIR`), in small projects holding the repo's `.clang-format`: a `.c` and a `.h` come out in 1TBS with the star by the name; a file in `external/` is left as written; a byte-order mark is skipped. Run by `make test`.
