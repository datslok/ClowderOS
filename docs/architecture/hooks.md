# Claude Code hooks

Covers: `.claude/settings.json`, `tools/hooks/claude_hooks.py`, `tools/hooks/test_claude_hooks.py`

Checks Claude Code runs around Claude's own tool calls, from Ocelot, so the hard rules a script can check are checked instead of remembered. They run only while Claude works: nothing of them is in Whisker. One script holds them all, each a named check: `python -I tools/hooks/claude_hooks.py <check>`, the hook event as JSON on stdin, registered in `.claude/settings.json`.

## How a check answers

- **Block:** exit code 2 with the reason on stderr. Claude Code cancels the call (or, for Stop, the end of the turn) and shows the reason to Claude.
- **Ask:** a PreToolUse permission question (`permissionDecision` `ask`) shown to the user, who decides.
- **Pass:** exit code 0, nothing printed.

The event is read as UTF-8 with an optional byte-order mark, which a PowerShell pipe puts first. A check that crashed would let the call through, so the tests feed it one.

## The checks

| Check | Event | Does |
|---|---|---|
| `commands` | PreToolUse, Bash and PowerShell | Blocks forbidden flags in a build, breaks of the branch flow, and QEMU started shown or unnamed; asks before slow runs |
| `build-files` | PreToolUse, Edit and Write | Blocks a forbidden flag written into the `Makefile` (or a `.mk` file) outside a `#` comment |
| `format` | PostToolUse, Edit and Write | Formats the C file just written with `.clang-format` |
| `qemu` | Stop | Keeps the turn going while one of Claude's QEMUs runs |

**Forbidden flags** (rule 5): `-DNDEBUG` removes the asserts, `-ffast-math` changes floating-point results, `-Ofast` turns `-ffast-math` on. A command is blocked only when it builds (its program is make, Clang, GCC or a linker) or sets a `FLAGS` variable, so searching for or writing about the flags passes.

**The branch flow** (rule 12): on `main`, every commit is blocked except the one finishing a merge (`MERGE_HEAD` exists), docs-only ones too. A merge into `main` needs `--no-ff`; `--abort`, `--continue` and `--quit` pass.

**Slow runs:** make building the `ltp`, `kselftest` or `gvisor` target (Linux's test suites in QEMU, planned in `docs/research/OS_PLAN.md`) asks the user. The names are matched whole, so `build/ltp-notes` passes.

**QEMU by hand** (rule 2): a `qemu-system-*` command is blocked unless it has `-display none` and is named as Claude's: `-name claude` or `-name claude-<what>` (also `-name guest=claude,...`). The QEMU runner names its copies the same way.

**Leftover QEMU** (rule 2): when Claude's turn ends, any running `qemu-system-*` whose command line carries Claude's name blocks the end, with how to stop it. The user's and other projects' QEMUs are never named, so never touched; a name merely starting with "claude", such as `claudette`, is not Claude's. `tasklist` looks first, as it is quick and almost always finds nothing; only then PowerShell reads the command lines, which is slower. It blocks every time, a Stop hook already fired or not: a QEMU Claude started, Claude can stop.

**Formatting** (`.claude/rules/code-style.md`): a C file Claude wrote that is ours to format (`wants_format`, from `docs/architecture/format-check.md`) is formatted in place with the project's `.clang-format`. The project is found from `CLAUDE_PROJECT_DIR`, not the event's `cwd`, which a `cd` moves. A missing or failing `clang-format` is shown to Claude, never silent.

## Reading a command line

A check sees each program a line runs, never text that only names one. Heredoc bodies are dropped. Quoted text is masked while the line is split at `;`, `|`, `&&`, `||` and line breaks, so a `;` in a commit message starts no command. Each command's program is its first word after PowerShell's `&` and bash's `VAR=value`, by bare name (`C:\msys64\usr\bin\Make.EXE` is `make`). Its words have quoted text emptied, for the program and target checks; its text keeps the quotes, where a flag may hide (`KERNEL_CFLAGS="-O2 -DNDEBUG"`).

## Cost

About 50 ms per shell command or file edit (one Python start); at the end of a turn, one `tasklist`, and PowerShell only when a QEMU runs. Nothing for the user's machine otherwise, nothing in the kernel.

## Tests

`tools/hooks/test_claude_hooks.py` (`unittest`), run by `make test`: each check's logic fed made-up commands and process lists, and the script run end to end as Claude Code runs it (argument, JSON on stdin, `CLAUDE_PROJECT_DIR`). The format test runs small projects holding the repo's `.clang-format`. Planted bugs run with `-B` after deleting Python's `__pycache__` folder in `tools/hooks/`, as for the docs check.
