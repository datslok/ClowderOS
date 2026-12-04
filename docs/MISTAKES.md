# Mistakes

Everything that goes wrong in Claude's work on ClowderOS: a shell that crashes, a command eaten or blocked, a bug made, a tool misread. **Rule (the user's, Dec 3 2026, from Caracal; here Dec 4 2026):** each goes here when it happens; one already here gets its count raised and its date updated. At 3, Claude proposes a rule, a skill or a hook that prevents it, and the line says which one was made.

Counts before Dec 4 2026 weren't kept: those mistakes start at 1, noted "earlier". Caracal, the user's language, keeps the same log of the same tools' mistakes; a hook it earned may be ported before the count here reaches 3.

| Mistake | Count | Last | What prevents it |
|---|---|---|---|
| A plant script read the test runner's last line from stderr only; with nothing there it crashed before reporting (the file was restored) | 1 | Dec 4 2026 | Read stdout and stderr together, and the exit code |
| A rename by PowerShell's `-replace` on a file read with `Get-Content`: read as cp1252, it garbled the file's UTF-8, and `-replace` ignores case, so it renamed a second name; restored from git | 1 | Dec 4 2026 | Edit with Edit (tooling rule), even a rename |
| The Bash tool turns `\n` inside a heredoc's body into a real line break (a `\0` into a null byte), so a replacement matched nothing or a file was damaged; 14 times in Caracal; blocked by the hook once in `random-reseed`, twice in `serial-commands`, nothing lost | 4 | Dec 4 2026 | Hook (`mistakes-log`): a heredoc whose body holds a backslash is blocked; use Write or Edit |
| The branch hook checks a command before it runs, so `git checkout -b x && … git commit` in one command was refused as a commit on `main`; 3 times in Caracal | 1 (earlier) | earlier | Hook (`mistakes-log`): a branch made earlier in the command, joined by `&&`, counts; otherwise the refusal says to join with `&&` |
| `make \| grep -m` stopped early (every compile line holds `-Werror`), make died before linking and a stale exe ran; again as PowerShell's `make \| Select-String \| Select-Object -First 40` (make exited 255 mid-build) | 2 | Dec 4 2026 | Read build output whole (`.claude/rules/tooling.md`) |
| `make` output grepped for "error" alone matched every `-Werror` (again with `Select-String -Pattern "error"`) | 2 | Dec 4 2026 | Grep for `error:` |
| A planted bug left a variable unused, the build failed `-Werror`, and the old exe "passed"; twice more in `kaslr` (a parameter, a function), once in `serial-commands` (a function), each reported BUILD FAILED by the script | 4 | Dec 4 2026 | The plant script checks each build succeeded (`add-test` skill, tooling rule); made at 3 (`random-reseed`): the skill says a plant dropping a name's last use adds `(void)name;` |
| The suite's docs check failed on a skill line past 400 characters and a new header on no doc's `Covers:` line | 1 | Dec 4 2026 | Run `python -I tools/docs_check.py` after editing docs or adding a file, before the suite |
| A Bash command began with a stray `cat > /dev/null`, which waited on input until the tool's 2-minute timeout; nothing after it ran | 1 | Dec 4 2026 | No `cat` without a file in a command |
| A plant's text copied from before the format hook rewrapped the line no longer matched (`main.c`'s settings list); the script's assert stopped it | 1 | Dec 4 2026 | Copy a plant's text from the file as it is now |
| A planted file restored with PowerShell's `Copy-Item` kept its old time, so make kept the planted object and the suite failed | 1 (earlier) | earlier | Restore by writing the file |
| MSYS2's programs run from Git Bash lose `USERPROFILE`, so `make test` stopped at the personal check's tests | 1 (earlier) | earlier | Build and test from PowerShell (tooling rule) |
| PowerShell 5.1's `Set-Content -Encoding utf8` adds a byte-order mark | 1 (earlier) | earlier | Append from Bash, or write through another tool |
| `cmd /c` inside a `powershell -File` script opened a dialog on the user's screen | 1 (earlier) | earlier | `Start-Process -NoNewWindow -Wait -PassThru` (tooling rule) |
| `gpg --verify` hung on its agent | 1 (earlier) | earlier | `gpgv --keyring <exported key file>` |
| clang-format split adjacent string literals (asm, tests, two log lines in `init/memory.c`, one committed so); twice more in `kaslr`, both stopped by the hook | 5 | Dec 4 2026 | Hook (`split-literal-hook`): the format hook tells Claude when a formatted file gains a split literal; `// clang-format off/on` around the call |
| Merging a branch that untracks a file deleted the working copy (`.vscode/settings.json`, restored from git) | 1 (earlier) | earlier | Before merging, list the files the branch deletes (`git diff --name-status main...`) |
| A new boot log line pushed `boot-screen-large-test`'s expected line off its 45-row screen; seen only in the suite | 1 | Dec 4 2026 | Run `boot-screen-large-test` after adding a boot line before memory's last |
