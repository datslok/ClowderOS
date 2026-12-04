---
name: drive-qemu
description: Use before booting the kernel in QEMU for any reason (a check, a screenshot, a test, debugging a boot), to run it hidden, seconds long, read what it did, and leave none running.
---

# Drive QEMU

How the runner works: `docs/architecture/qemu-runner.md`. CLAUDE.md rule 2 in short: hidden, a serial log, seconds long, closed in the same step.

1. **Build first:** `make boot` (the normal boot folder, `build/boot/`) or `make boot-tests` (builds and runs every boot test; one by its name, such as `make boot-panic-test`). From PowerShell, with the MSYS2 prefix in CLAUDE.md.
2. **Run through the runner, never QEMU by hand:** `python -I tools/qemu_run.py <name> [--boot <folder>] [--timeout <seconds>] [--screendump]`. The name says what the run is for (`hello-check`); lowercase, digits, dashes. Keep the time limit at seconds; never above a minute unless the user asks.
3. **Read the outcome line:** `passed` (exit 0); `timed out` (2): normal for a kernel that only halts, a hang otherwise; `failed`, `kernel code`, `QEMU failed` or `QEMU closed` (1).
4. **Read the serial log** `build/<name>.log`. Limine and the firmware write escape codes; strip them: `cat -v build/<name>.log | sed 's/\^\[\[[0-9;?]*[A-Za-z]//g' | tr '\r' '\n'`. A Limine `PANIC` names what it could not do.
5. **Ask a running kernel** with commands over its serial port: boot it with `serial_commands` on its command line and give the runner `--serial-when "listening on COM1" "memory"` (more pairs chain, each sent once its text is in the log; `help` lists the commands, `quit` ends a `test-exit` boot). The replies are in the log, `command: > memory` then its lines.
6. **Look at the screen** when it matters: `--screendump` saves `build/<name>.png` at the time limit; open it with Read. Black means nothing was drawn (Limine clears the screen). A test of the screen waits for a log line instead (`--screen-when`) and reads it back as text (`--expect-screen`, as `boot-screen-test`).
7. **Check none is left:** `tasklist | grep -i qemu` (or `Get-Process qemu-system-*`) prints nothing. The runner kills QEMU whatever happens, and the Stop hook blocks the turn's end while one of Claude's runs. If one is left, stop it by its process id and say so.
8. **Never** boot the real PC, write to a disk, or use a shown window unless the user asks (CLAUDE.md rules 2 and 3); asked to show it, run the runner with `--visible` in the foreground (a tool time limit of 600 s), so it waits for the user to close the window; a QEMU of the user's (not named `claude-...`) is never touched.
9. **Two failed boots, then stop** (rule 14): say what the log shows and what might explain it, and suggest research.
