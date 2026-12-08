# Claude Code hooks

Covers: `.claude/settings.json`, `tools/hooks/claude_hooks.py`, `tools/hooks/test_claude_hooks.py`

Checks Claude Code runs around Claude's own tool calls, from Ocelot, so the hard rules a script can check are checked instead of remembered. They run only while Claude works: nothing of them is in Whisker. One script holds them all, each a named check: `python -I tools/hooks/claude_hooks.py <check>`, the hook event as JSON on stdin, registered in `.claude/settings.json`.

## How a check answers

- **Block:** exit code 2 with the reason on stderr. Claude Code cancels the call (or, for Stop, the end of the turn) and shows the reason to Claude.
- **Ask:** a PreToolUse permission question (`permissionDecision` `ask`) shown to the user, who decides.
- **Remind:** a PreToolUse message (`systemMessage` for the user, `additionalContext` for Claude); the call runs.
- **Pass:** exit code 0, nothing printed.

The event is read as UTF-8 with an optional byte-order mark, which a PowerShell pipe puts first. A check that crashed would let the call through, so the tests feed it one.

## The checks

| Check | Event | Does |
|---|---|---|
| `commands` | PreToolUse, Bash and PowerShell | Blocks forbidden flags in a build, disk writes, QEMU started shown or unnamed, a heredoc with a backslash, feeding an interpreter or writing a file, Python left at its prompt, `cat` without a file, `sed` changing a file by line number, `make`'s output cut short or searched for `error` without its colon, breaks of the branch flow, and a commit on a feature branch changing code but not `ROADMAP.md`; asks before slow runs, and before a boot while Overwatch runs; reminds of the docs before a commit |
| `build-files` | PreToolUse, Edit and Write | Blocks a forbidden flag written into the `Makefile` (or a `.mk` file) outside a `#` comment |
| `format` | PostToolUse, Edit and Write | Formats the C file just written with `.clang-format`; tells Claude when it split a string literal |
| `qemu` | Stop | Keeps the turn going while one of Claude's QEMUs runs |

**Forbidden flags** (rule 5): `-DNDEBUG` removes the asserts, `-ffast-math` changes floating-point results, `-Ofast` turns `-ffast-math` on. A command is blocked only when it builds (its program is make, Clang, GCC or a linker) or sets a `FLAGS` variable, so searching for or writing about the flags passes.

**Disk writes** (rule 3): Claude writes to no disk; only the user's own command writes, to the USB stick named by serial. Blocked:

- **Programs** (`DISK_PROGRAMS`): `diskpart`, `format`, `dd`, `mkfs*`, `cipher`, `fsutil`, `chkdsk`, `bcdboot`, `bcdedit`, `manage-bde`, `mountvol`, the Linux partitioners, and the user's `usb_stick_write` script. Some have read-only uses; Claude reads with `Get-Disk`, `Get-Partition` and `Get-Volume` instead, so no flag is guessed at.
- **Cmdlets** (`DISK_CMDLET`): PowerShell's storage and BitLocker ones that change something (`Clear-Disk`, `Format-Volume`, `New-Partition`, `Set-Disk`, `Enable-BitLocker`...); the `Get-` ones pass.
- **Hidden in a launcher:** the text after a program that runs text (`LAUNCHERS`: the shells, Python, `Start-Process`, `Invoke-Expression`, `sudo`) is split into words, quotes included, so `powershell -Command "Clear-Disk 2"` is caught. Elsewhere quoted text names nothing, so a commit message about `diskpart` passes.
- **Raw drives** (`RAW_DRIVE`) anywhere in the line: `\\.\PhysicalDrive0`, `\\.\E:`, Git Bash's `//./` and `/dev/sda`.

It guards against Claude's mistakes; it is not a sandbox. A script Claude wrote could still call a writer: Windows refuses those without administrator rights, which Claude does not have.

**The branch flow** (rule 12): on `main`, every commit is blocked except the one finishing a merge (`MERGE_HEAD` exists), docs-only ones too. A merge into `main` needs `--no-ff`; `--abort`, `--continue` and `--quit` pass. The branch is read before the command runs, so a branch made in the same command (`git checkout -b`, `git switch -c`, their capital and long forms) counts for the commands after it only through a chain of `&&`: after `;`, a line break or `||`, the commit runs even when making the branch failed, so it counts as on `main`. The refusal says so.

**Heredocs** (`docs/MISTAKES_FIXED.md`): a heredoc whose body holds a backslash is blocked. The Bash tool turns an escaped line break in one into a real one (14 times in Caracal, whose hook this is); the refusal says to write the script with Write, or change the file with Edit. One is also blocked, backslash or not, when its text reaches an interpreter (Python, Perl, Node, Ruby: the program holding the `<<`, or one reading it through a pipe after) or when that chain writes a file (`>`, `>>`, `&>`, `tee`; not `2>&1` or `/dev/null`): docs were edited so three times around Edit and Write. Text fed to a program writing nothing (`git commit -F -`) passes. A body may be empty, and one without its closing word runs to the command's end, as bash reads it; `<<<` (a here-string) is no heredoc.

**Python's prompt** (`docs/MISTAKES_FIXED.md`, at 4): Python with no script, or `-`, is blocked unless a pipe or a file feeds it: it would wait at its prompt until stopped. `/dev/null` is no file here, as Windows takes it for a console. `-c`, `-m`, `--version` and the like pass.

**`cat` without a file** (`docs/MISTAKES_FIXED.md`, at 3): `cat` with no file, or `-`, is blocked unless a pipe, `<` or a heredoc feeds it: it would wait for typing until stopped.

**`sed` by line number** (`docs/MISTAKES_FIXED.md`, at 3): `sed -i` whose script starts at a line number, or at a range ending in one, is blocked: the number is easily the wrong line. Edit changes a file by its text. Only each script's first address is read; reading by number (`sed -n 1,20p`) and changing by text pass.

**`make`'s output** (`docs/MISTAKES_FIXED.md`, both at 3): in a pipeline starting with `make`, a reader that stops early is blocked (`head`, `grep -m` or `--max-count`, `Select-Object -First` or `select -first`): it closes the pipe, `make` dies before it links and a stale exe runs. So is a search (`grep`, `Select-String`, `sls`, `findstr`) whose text holds `error` without a colon after it, in any case: every compile line's `-Werror` matches it. The refusals say to write the output to a file and to search for `error:`. Readers of the whole output (`tail`, `Select-Object -Last`) and other programs' pipelines pass.

**The roadmap line** (rule 4, and Docs in `CLAUDE.md`): on a feature branch, a commit changing code (`src/`, `tests/`, `tools/`, the root build files) must change `ROADMAP.md` too, ticking or rewriting its step's line, or listing the stage it finishes. Docs-only commits and merge commits pass. It cannot see a split only announced in chat: the stages go on the roadmap before their code.

**Slow runs:** a build command (`BUILDERS`: make, Clang, the linkers) naming the `ltp`, `kselftest` or `gvisor` target (Linux's test suites in QEMU, planned in `docs/research/OS_PLAN.md`) asks the user. The names are matched whole, so `build/ltp-notes` passes.

**Boots during a game** (`docs/MISTAKES_FIXED.md`, at 3): a command that boots QEMU (`make test`, a boot test, the runner, the visible suite, QEMU itself, a scratchpad script named `boots`, `bootplants` or the like) asks the user while Overwatch runs. Only such a command looks at the process list. A game started later, during the run, is not seen.

**QEMU by hand** (rule 2): a `qemu-system-*` command is blocked unless it has `-display none` and is named as Claude's: `-name claude` or `-name claude-<what>` (also `-name guest=claude,...`). The QEMU runner names its copies the same way.

**Leftover QEMU** (rule 2): when Claude's turn ends, any running `qemu-system-*` whose command line carries Claude's name blocks the end, with how to stop it. The user's and other projects' QEMUs are never named, so never touched; a name merely starting with "claude", such as `claudette`, is not Claude's. `tasklist` looks first, as it is quick and almost always finds nothing; only then PowerShell reads the command lines, which is slower. It blocks every time, a Stop hook already fired or not: a QEMU Claude started, Claude can stop.

**Formatting** (`.claude/rules/code-style.md`): a C file Claude wrote that is ours to format (`wants_format`, from `docs/architecture/format-check.md`) is formatted in place with the project's `.clang-format`. The project is found from `CLAUDE_PROJECT_DIR`, not the event's `cwd`, which a `cd` moves. A missing or failing `clang-format` is shown to Claude, never silent. On a line past 120 columns clang-format splits adjacent string literals mid-word (`"wai" "t"`), three times in this repo (`docs/MISTAKES_FIXED.md`): when a file has more joins of literals (`"a" "b"`, on one line or across lines) after formatting than before, the hook exits 2, naming the file, so Claude puts the call between `// clang-format off` and `// clang-format on` or shortens it.

## Before a commit

Two reminders, never blocks: a number retuned on purpose vanishes too, and most commits (fixes, tuning) change nothing a doc describes. Changes are measured against `HEAD`, new files included, since `git add -A && git commit` stages in the same command.

- **Vanished facts** (`.claude/rules/docs.md`, "Compact, never lose meaning"): each fact a changed doc had at `HEAD` that no doc has now, by the doc it was in, at most 30. Facts are backticked names, link targets, and numbers that say something: a decimal, two digits or more, or a unit. A current doc's fact (`is_current_doc` in the docs check) is kept only by a current doc, so the build log naming it does not stand in for its description dropped from an architecture file. The roadmap's, build log's and research's facts may move anywhere.
- **Docs reminder:** changed code whose architecture file did not change, by that file. Code is anything in `src/`, `tests/` or `tools/`, the root build files, and whatever a `Covers:` line claims; never a doc. Its file is the one with the longest covering prefix (`covering_docs` in the docs check); code no line claims is named too, so it gets a home.

## Reading a command line

A check sees each program a line runs, never text that only names one. Heredoc bodies are dropped. Quoted text is masked while the line is split at `;`, `|`, `&&`, `||` and line breaks, so a `;` in a commit message starts no command; a command after a lone `|` is marked as reading the one before. Each command's program is its first word after PowerShell's `&` and bash's `VAR=value`, by bare name (`C:\msys64\usr\bin\Make.EXE` is `make`). Its words have quoted text emptied, for the program and target checks; its text keeps the quotes, where a flag may hide (`KERNEL_CFLAGS="-O2 -DNDEBUG"`).

## Cost

One Python start per shell command or file edit; before a commit, a few git calls and one read of every doc, since a fact may have moved to any of them; at the end of a turn, one `tasklist`, and PowerShell only when a QEMU runs. Nothing for the user's machine otherwise, nothing in the kernel.

## Tests

`tools/hooks/test_claude_hooks.py` (`unittest`), run by `make test`: each check's logic fed made-up commands and process lists, and the script run end to end as Claude Code runs it (argument, JSON on stdin, `CLAUDE_PROJECT_DIR`). The format test runs small projects holding the repo's `.clang-format`. Planted bugs run with `-B` after deleting Python's `__pycache__` folder in `tools/hooks/`, as for the docs check.
