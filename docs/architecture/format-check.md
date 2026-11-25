# The format check

Covers: `.clang-format`, `tools/format_check.py`, `tools/test_format_check.py`

A Python script that fails when a C file of ours does not match `.clang-format`. The hook formats each file Claude writes (`docs/architecture/hooks.md`); this check catches files edited by hand.

| Command | Does |
|---|---|
| `python -I tools/format_check.py` | Prints each unformatted file as `format: path: does not match .clang-format`; exit code 1 on any |
| `python -I tools/test_format_check.py` | Its tests, also run by `make test` |

## The style file

`.clang-format` is Ocelot's without its C++-only lines (templates, `public:`): LLVM's base, 4 spaces, 120 columns, braces attached and inserted on every branch (1TBS), and `PointerAlignment: Right` (`char *name`, the user's choice: `.claude/rules/code-style.md`). Version: the `clang-format` of Clang 23.1.3.

## Which files

**Ours to format:** every `.c` and `.h` inside the project, outside `build/` and `external/` (Limine and uACPI, vendored unmodified). `wants_format` decides it, for this check and for the hook alike. The walk never enters `build/`, `external/` or `.git/`, so build output costs nothing.

**clang-format** comes from `PATH`, else from MSYS2's `C:\msys64\ucrt64\bin` (`clang_format`, shared with the hook). Not finding it is a problem, never a pass.

## How it runs

- **In batches:** `clang-format --dry-run --Werror` over 200 files a run, from the repo root, so its complaints name repo paths. One run for all files would be fastest, but a Windows command line holds 32767 characters. Its cost grows with the C files, and only while it runs.
- **One problem per file,** however many lines are off, in path order.
- **A failure naming no file** (a bad `.clang-format`, a crash) is a problem with clang-format's own message, so a broken run never passes.

## Tests

`tools/test_format_check.py` builds small repos holding the project's `.clang-format`. It covers which files count, formatted and unformatted files, skipped folders, a file past the first batch, clang-format missing or failing.
