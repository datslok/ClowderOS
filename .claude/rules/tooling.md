---
paths:
  - "**"
---

# Tooling on this Windows PC

Each of these cost a failed run or lost work in one of the user's projects (Oct-Nov 2026). How the build works: `docs/architecture/build.md`.

- **Build and test from PowerShell** with the MSYS2 prefix (CLAUDE.md). From Claude's Git Bash, MSYS2's programs lose `USERPROFILE`, so Python's `Path.home()` fails and `make test` stops at the personal check's tests. The user's own PowerShell has MSYS2 on `PATH`: give them bare commands.
- **Edit files with Edit and Write,** never Python or `sed` fed through a shell heredoc: backslash escapes arrive changed (a backslash-n became a real line break), so a replacement matches nothing or the file is damaged; a hook blocks a heredoc holding a backslash, feeding an interpreter or writing a file. Scripts (planted bugs, bulk edits) are written with Write to the scratchpad, then run.
- **A backslash-u escape in Write or Edit text arrives as the real character;** check such files afterwards.
- **Line endings:** open files in Python with `encoding="utf-8", newline=""` (the machine's default is cp1252); `sed -i` can flip them. PowerShell's `Set-Content -Encoding utf8` writes a BOM, and `cat >>` cannot append a here-string: append from Bash.
- **PowerShell 5.1:** no backticks in double-quoted strings, no perl with backslashes, here-strings split for `git commit` (use `-F`). Never `cmd /c` inside a `powershell -File` script (it opened a dialog on the user's screen): run programs with `Start-Process -NoNewWindow -Wait -PassThru` and read `.ExitCode`.
- **Read build output whole:** never `make | grep -m`, as every compile line holds `-Werror`, grep stops early, make dies before it links and a stale exe runs; for the same reason search it for `error:`, never `error` (both blocked by the hook in a pipeline; a file read later is not). After every edit by script, clang-format the touched files: the format hook only sees Edit and Write.
- **Planted bugs:** the plant script checks each build succeeded (a plant leaving a variable unused fails `-Werror`, and the old exe "passes") and restores the file whatever happens, by writing it (PowerShell's `Copy-Item` keeps the old time, so make keeps the planted object and the suite fails). Delete `__pycache__` and run Python with `-I -B` when planting in tools.
- **Windows programs from Python** need `./`, backslashes or an absolute path, not a relative path with forward slashes.
- **Hooks:** the Bash hook runs before a command, so a branch made in it counts for a commit only when joined by `&&` (`git switch -c x && git commit`). While the background suite runs, the Stop hook complains about its QEMUs: wait on the runner's PowerShell with `Wait-Process`, never kill them.
- **Git:** merging a branch that untracks a file deletes the working copy (`.vscode/settings.json` was lost so, restored from git).
- **Linux's source:** when raw.githubusercontent.com refuses (429), `gh api -H "Accept: application/vnd.github.raw" repos/torvalds/linux/contents/<path>`.
- **Others:** `gpg --verify` hangs (its agent), use `gpgv --keyring <exported key file>`; QEMU's `fat:<dir>` drives must be `readonly=on` on virtio-blk, not q35's IDE; no `rm` on a path built from shell variables; never get around Windows Application Control blocking a program, tell the user; conda is not on the tools' `PATH`, run the environment's `python.exe` directly.
