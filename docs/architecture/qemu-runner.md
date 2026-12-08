# The QEMU runner

Covers: `tools/qemu_run.py`, `tools/test_qemu_run.py`, `tools/screen_check.py`, `tools/test_screen_check.py`, `.claude/skills/drive-qemu/SKILL.md`

One script boots the kernel in QEMU the way CLAUDE.md rule 2 asks: hidden, named as Claude's, a serial log, seconds long, and closed before it returns. Tests and the `drive-qemu` skill (`.claude/skills/drive-qemu/SKILL.md`) run QEMU through it, never by hand.

| Command | Does |
|---|---|
| `python -I tools/qemu_run.py <name>` | Boots `build/boot/` (`make boot` first) as QEMU named `claude-<name>`; the serial log in `build/<name>.log` |
| `... --boot <folder>` | Boots another boot folder: `build/<name>/` for a boot test |
| `... --timeout <seconds>` | The time limit, 10 s by default (`TIMEOUT_S`), 60 s for a boot test (the Makefile's `BOOT_TEST_TIMEOUT`), 300 s with `--visible` (`VISIBLE_TIMEOUT_S`) |
| `... --smp <count>` | QEMU's CPUs (`-smp`), a count and `key=count` pairs only, as `4,maxcpus=8` (4 CPUs, 4 hotplug slots the MADT lists disabled); one without it |
| `... --no-hpet` | q35 without its HPET (`-machine q35,hpet=off`), so the shared timer runs on the PIT (`docs/architecture/time.md`) |
| `... --date <YYYY-MM-DDThh:mm:ss>` | The battery clock's date at power-on (`-rtc base=`), else the PC's own (`docs/architecture/clock-calls.md`) |
| `... --cpu <model>` | QEMU's CPU model (`-cpu`); without it QEMU's default with RDRAND and RDSEED (`qemu64,+rdrand,+rdseed,+x2apic`), which the kernel needs to seed its random numbers (`docs/architecture/random.md`), and x2APIC, which every real machine we aim at has (`docs/architecture/apic.md`); `max` has what the default lacks (1 GiB pages, SMEP, SMAP, UMIP) |
| `... --screen <W>x<H>` | The screen's size, 1280x800 by default (`SCREEN`); past 2048x2048 QEMU's VGA needs more than its 16 MiB of video memory |
| `... --visible` | Only when the user asks: QEMU in its own window (titled `claude-<name>`), the run waiting until they close it, `window closed`, or the time limit |
| `... --screendump` | At the time limit, the screen in `build/<name>.png` |
| `... --want panicked` | A pass needs the kernel to panic instead (a boot test that panics on purpose); `passed` by default |
| `... --expect <text>` | A pass needs the text in the serial log too; repeatable, each missing one printed |
| `... --expect-in-order <text>` | A pass needs the text after the one given before it: repeated, a chain in order; each from the first out of place printed. Missing or out of order counts as `serial text missing` |
| `... --expect-before <first> <then>` | A pass needs `then` after `first`'s first place: for texts whose order among themselves is not fixed (cores answering in any order); repeatable, each pair out of order printed |
| `... --reject <text>` | A pass needs the text absent from the serial log (a call stack through the wrong frame); repeatable, each found one printed |
| `... --screen-when <text>` | Once the serial log holds the text, the screen in `build/<name>.ppm` and QEMU closed: `screen taken`, the ending wanted then, for a kernel that waits so its screen can be checked |
| `... --monitor-when <text> <command>` | Once the serial log holds the text, the command goes to QEMU's monitor (QMP's `human-monitor-command`): `nmi`, later `mce`, for a kernel waiting for it; repeatable, sent in order, one whose text never comes holding back the rest |
| `... --serial-when <text> <command>` | Once the serial log holds the text, the command goes to the kernel through its serial port, ended by CR, for a kernel booted with `serial_commands` (`docs/architecture/commands.md`); printable ASCII only; repeatable, sent in order, one whose text never comes holding back the rest |
| `... --expect-screen <text>` | A pass needs the screen to show the text too, read back by `tools/screen_check.py`; `#rrggbb <text>` wants its every cell in that colour; repeatable, each missing one printed |
| `... --progress <total>` | The boot is one of a list of that many (`make boot-tests`, several at once): once it ends, it claims the first free place by creating `build/boot-places/<n>`, which only one boot can do, so boots ending together never share one (make empties the folder first), and a line in the progress bar's look goes to the window's screen, `[#####----]  19%  5/26  boot-xapic-test  passed in 3.1 s` (`docs/architecture/tests.md`) |
| `python -I tools/test_qemu_run.py` | Its tests, also run by `make test`; no real QEMU starts |

A name is lowercase letters, digits and dashes, since it goes into QEMU's arguments and file names.

## How a run ends

| Way | Reported as | Exit code |
|---|---|---|
| The kernel writes `0x10` to `isa-debug-exit` | `passed` | 0 |
| The same, but an `--expect` text is not in the serial log, or an ordered one is out of order | `serial text missing` | 1 |
| The same, every `--expect` found, but a `--reject` text is in the serial log | `serial text rejected` | 1 |
| The kernel writes `0x20` | `failed` | 1 |
| The kernel panics: `0x30` (`src/arch/qemu.h`) | `panicked`; `passed` with `--want panicked` and every `--expect` found | 1, or 0 when wanted |
| The kernel passes when a panic was wanted | `passed, not panicked` | 1 |
| The kernel writes another value `v` | `kernel code v` | 1 |
| The time limit | `timed out` (the screen saved first when asked) | 2 |
| `--screen-when`'s text in the serial log | `screen taken`; `passed` when every `--expect` is in the log and every `--expect-screen` on the screen, else `serial text missing` or `screen text missing` | 0, or 1 |
| QEMU's own error (status 1, or any even status) | `QEMU failed` | 1 |
| QEMU closed with status 0 (the guest powered off) | `QEMU closed` | 1 |
| The user closes a `--visible` window | `window closed`, its normal end | 0 |

**`isa-debug-exit`** sits at QEMU's default port, `0x501` (`EXIT_PORT`). A value `v` written there ends QEMU at once with status `(v << 1) | 1` (QEMU's source, debugexit.c), always odd. QEMU's own errors exit with 1, which is `v = 0`, so the kernel never writes 0. Pass `0x10` and fail `0x20` are Asterinas's values (its OSDK reads them the same way and never decodes a 1).

**The serial log** is searched as bytes, since firmware writes escapes that are not UTF-8, and only after a pass: any other outcome stands as it is. So the boot test checks that the kernel's serial port works, not only its exit code.

**At the time limit** the runner asks QEMU over QMP for the screen (`screendump`, PNG), then sends `quit`. **With `--screen-when`** it reads the serial log every `POLL_S` (50 ms) and does the same once the text is there, in PPM, which the check reads without a decoder. QEMU not gone after `QUIT_GRACE_S` (2 s) is killed. An error inside the runner kills it too: QEMU never outlives the call.

## QEMU's arguments

- `-name claude-<name> -display none`: the hooks block a QEMU not hidden or not named so, and find Claude's leftover ones by the name (`docs/architecture/hooks.md`). Only the runner's `--visible` drops `-display none`, when the user asks to watch: QEMU's own window, still named, still closed before the runner returns.
- `-machine q35 -m 256M -no-reboot`: a modern PC; a triple fault ends QEMU instead of restarting it.
- OVMF as read-only flash, from QEMU's own share folder (beside its program folder); no settings store, as nothing is saved between boots.
- The boot folder as a read-only virtio disk (`fat:build/boot`), from `docs/architecture/external.md`. QEMU runs from the repo root and the paths are relative: in `fat:<folder>`, a drive letter's colon would end the path.
- `-vga none -device VGA,xres=1280,yres=800`: one screen of a named size (`SCREEN`, or `--screen`'s), not QEMU's default (its EDID prefers 1280x800 today), so the screen tests' pictures stay the same: 160x50 cells of 8x16, filling it exactly.
- `-device isa-debug-exit,iobase=0x501`: the port the kernel writes its exit code to (above).
- `-serial file:build/<name>.log`, and `-qmp` on `127.0.0.1` at a free port: this machine only.
- With `--serial-when`, the serial port is a socket instead, `-chardev socket,id=serial0,host=127.0.0.1,port=<free>,server=on,wait=off,logfile=build/<name>.log` and `-serial chardev:serial0`: QEMU still writes everything the kernel sends to the log (every backend takes `logfile`, QEMU's docs). The runner connects once QEMU listens, as to QMP, and a thread reads and drops what comes out, so the socket's buffer never fills and stalls the kernel's port.
- QEMU's software CPU (TCG), not Windows' WHPX: boots take seconds either way and TCG behaves the same on every machine; a measurement decides if that changes.

## QMP

QEMU's control channel: JSON, one object a line. While a `--screen-when`, `--monitor-when` or `--serial-when` text waits, the runner reads the serial log every `POLL_S` (50 ms). The runner reads QEMU's greeting, sends `qmp_capabilities`, and skips events (`"event"`) that arrive between replies. `quit` may close the connection before its reply, which QMP's spec allows, so that is not an error. Connecting retries every `CONNECT_TRY_S` (0.1 s) until QEMU listens: Windows answers a port nobody listens on only after retrying for the whole timeout, so one long try would cost seconds.

## Reading the screen back

`tools/screen_check.py` turns QEMU's PPM picture back into text, so a boot test checks what the screen shows, not only the serial port:

- **The grid** is found as the console lays it out: as many of the font's cells as fit, centred (`docs/architecture/console.md`). The background is the first cell's top-left pixel, empty in every glyph of ours.
- **Each cell** is matched against a font's glyphs (`src/log/fonts/*.font`, read by `tools/font_build.py`): its pixels background or one colour, in a glyph's shape. The picture is read in every font of the kernel's and the one reading the most characters kept, so the check need not know how the kernel picks its font. A cell matching none, or in two colours, reads as unknown.
- **An expectation** is a text some row holds, or `#rrggbb <text>`, whose every non-blank cell is that colour. Yellow (`#e0b846`) has unequal red and blue, so a screen with the channels swapped fails it.
- **Cost:** grows with the screen's pixels times the fonts read, in Python.
- **Printed missing** with `ascii()`, so a text in box drawing cannot crash the runner on a console that cannot show it.

## Tests

`tools/test_qemu_run.py` checks the arguments, the decoding of every status, the search of the serial log, and runs against a stand-in: a small Python program given QEMU's arguments that serves QMP and exits, waits for `quit`, or ignores it. It checks the kernel's code arriving before the limit, the screen saved and `quit` at the limit, a QEMU deaf to `quit` killed, and QEMU killed when the runner fails; the screen taken once the log holds `--screen-when`'s text, and the time limit without it. `tools/test_screen_check.py` reads made-up pictures drawn as the console draws: the PPM header (comments, other formats refused), text and colours back from a centred grid, unknown cells, each expectation.

## Cost

Only when called: one QEMU for at most the time limit plus 2 s. Nothing otherwise.
