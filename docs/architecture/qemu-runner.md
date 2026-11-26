# The QEMU runner

Covers: `tools/qemu_run.py`, `tools/test_qemu_run.py`, `.claude/skills/drive-qemu/SKILL.md`

One script boots the kernel in QEMU the way CLAUDE.md rule 2 asks: hidden, named as Claude's, a serial log, seconds long, and closed before it returns. Tests and the `drive-qemu` skill (`.claude/skills/drive-qemu/SKILL.md`) run QEMU through it, never by hand.

| Command | Does |
|---|---|
| `python -I tools/qemu_run.py <name>` | Boots `build/boot/` (`make boot` first) as QEMU named `claude-<name>`; the serial log in `build/<name>.log` |
| `... --boot <folder>` | Boots another boot folder: `build/<name>/` for a boot test |
| `... --timeout <seconds>` | The time limit, 10 s by default (`TIMEOUT_S`) |
| `... --screendump` | At the time limit, the screen in `build/<name>.png` |
| `... --want panicked` | A pass needs the kernel to panic instead (a boot test that panics on purpose); `passed` by default |
| `... --expect <text>` | A pass needs the text in the serial log too; repeatable, each missing one printed |
| `python -I tools/test_qemu_run.py` | Its tests, also run by `make test`; no real QEMU starts |

A name is lowercase letters, digits and dashes, since it goes into QEMU's arguments and file names.

## How a run ends

| Way | Reported as | Exit code |
|---|---|---|
| The kernel writes `0x10` to `isa-debug-exit` | `passed` | 0 |
| The same, but an `--expect` text is not in the serial log | `serial text missing` | 1 |
| The kernel writes `0x20` | `failed` | 1 |
| The kernel panics: `0x30` (`src/arch/qemu.h`) | `panicked`; `passed` with `--want panicked` and every `--expect` found | 1, or 0 when wanted |
| The kernel passes when a panic was wanted | `passed, not panicked` | 1 |
| The kernel writes another value `v` | `kernel code v` | 1 |
| The time limit | `timed out` (the screen saved first when asked) | 2 |
| QEMU's own error (status 1, or any even status) | `QEMU failed` | 1 |
| QEMU closed with status 0 (the guest powered off) | `QEMU closed` | 1 |

**`isa-debug-exit`** sits at QEMU's default port, `0x501` (`EXIT_PORT`). A value `v` written there ends QEMU at once with status `(v << 1) | 1` (QEMU's source, debugexit.c), always odd. QEMU's own errors exit with 1, which is `v = 0`, so the kernel never writes 0. Pass `0x10` and fail `0x20` are Asterinas's values (its OSDK reads them the same way and never decodes a 1).

**The serial log** is searched as bytes, since firmware writes escapes that are not UTF-8, and only after a pass: any other outcome stands as it is. So the boot test checks that the kernel's serial port works, not only its exit code.

**At the time limit** the runner asks QEMU over QMP for the screen (`screendump`, PNG, which QEMU has since 7.1), then sends `quit`. QEMU not gone after `QUIT_GRACE_S` (2 s) is killed. An error inside the runner kills it too: QEMU never outlives the call.

## QEMU's arguments

- `-name claude-<name> -display none`: the hooks block a QEMU not hidden or not named so, and find Claude's leftover ones by the name (`docs/architecture/hooks.md`).
- `-machine q35 -m 256M -no-reboot`: a modern PC; a triple fault ends QEMU instead of restarting it.
- OVMF as read-only flash, from QEMU's own share folder (beside its program folder); no settings store, as nothing is saved between boots.
- The boot folder as a read-only virtio disk (`fat:build/boot`), from `docs/architecture/external.md`. QEMU runs from the repo root and the paths are relative: in `fat:<folder>`, a drive letter's colon would end the path.
- `-serial file:build/<name>.log`, and `-qmp` on `127.0.0.1` at a free port: this machine only.
- QEMU's software CPU (TCG), not Windows' WHPX: boots take seconds either way and TCG behaves the same on every machine; a measurement decides if that changes.

## QMP

QEMU's control channel: JSON, one object a line. The runner reads QEMU's greeting, sends `qmp_capabilities`, and skips events (`"event"`) that arrive between replies. `quit` may close the connection before its reply, which QMP's spec allows, so that is not an error. Connecting retries every `CONNECT_TRY_S` (0.1 s) until QEMU listens: Windows answers a port nobody listens on only after retrying for the whole timeout, so one long try would cost seconds.

## Tests

`tools/test_qemu_run.py` checks the arguments, the decoding of every status, the search of the serial log, and runs against a stand-in: a small Python program given QEMU's arguments that serves QMP and exits, waits for `quit`, or ignores it. It checks the kernel's code arriving before the limit, the screen saved and `quit` at the limit, a QEMU deaf to `quit` killed, and QEMU killed when the runner fails.

## Cost

Only when called: one QEMU for at most the time limit plus 2 s. Nothing otherwise.
