# The log

Covers: `src/log/`, `src/arch/frames.c`, `src/arch/frames.h`, `src/arch/cpu.h`

How the kernel tells what it does: lines with Linux's levels, kept in a ring, printed on the serial and screen consoles, and the panic. Why it is built so, with sources: `docs/research/LOGGING.md`.

## Writing a line

A file names its prefix before including `src/log/log.h`, as Linux's `pr_fmt`, then logs with the level's macro:

```c
#define LOG_PREFIX "boot: "
#include "log/log.h"

logInfo("memory map: %zu regions", count);
```

| Level | Macro | Linux's |
|---|---|---|
| 0 `LOG_EMERG` | `logEmergency` | `pr_emerg` |
| 1 `LOG_ALERT` | `logAlert` | `pr_alert` |
| 2 `LOG_CRIT` | `logCritical` | `pr_crit` |
| 3 `LOG_ERR` | `logError` | `pr_err` |
| 4 `LOG_WARNING` | `logWarning` | `pr_warn` |
| 5 `LOG_NOTICE` | `logNotice` | `pr_notice` |
| 6 `LOG_INFO` | `logInfo` | `pr_info` |
| 7 `LOG_DEBUG` | `logDebug` | `pr_debug` |

- **The format** is `lib/format.h`'s, checked by Clang at each call. A line is cut at `LOG_LINE_MAX - 1` (1023) bytes; one trailing newline is dropped, as the log ends each line itself. A level outside the eight is a warning, Linux's default for a line without one.
- **Rate-limited,** Linux's `printk_ratelimited`: `logWriteLimitedTo` writes the line only when its `struct RateLimit` (`src/lib/ratelimit.h`) allows it at the time given, after `<function>: N callbacks suppressed` when lines were held back; the NMI's and the machine checks' lines use it.
- **Printed** as Linux's: `[    1.000250] boot: memory map: 33 regions`, seconds and microseconds since boot from the log's `clock_ns`. Until the clock starts, once ACPI's tables are read, the time is 0, as Linux's first lines; then `clockStart` sets `clock_ns` to `clockNow` (`docs/architecture/time.md`); tests set a fake one.
- **Filtered when printed, not when kept:** a line prints when its level is below the console level, Linux's `console_loglevel`: 7 by default (`LOG_CONSOLE_LEVEL_DEFAULT`, all but debug), 4 for `quiet`, 10 for `debug`. Set from the command line by Linux's `loglevel=` (any number, as Linux's `get_option` takes, but not `7abc`), `quiet` and `debug`, the last one winning (`logSettings`, `docs/architecture/settings.md`). `ignore_loglevel` prints every line whatever the level, as Linux's; it is a boolean, as Linux's `printk.ignore_loglevel=`, where Linux's early `ignore_loglevel` ignores its value.

## The ring

`src/log/buffer.h`, Linux's printk buffer in small: every line is kept as a record (time, level, length, text; an 11-byte header), end to end in `LOG_BUFFER_SIZE` (64 KiB) of static memory, wrapping at its end. Full, the oldest records go. Each record has a sequence number, counting every line since boot.

- **Ready before any code runs:** `kernelLog` is set up statically, so lines logged before a console exists wait in the ring.
- **Readers keep a cursor** (the next sequence and its offset). A cursor whose record was dropped jumps to the oldest kept and counts what it missed.
- **Cost:** a line costs its length once into the ring and once out to each console, plus a header read for each record it drops; nothing runs while nothing is logged.

## Consoles

A `struct LogConsole` is a write function and its context (`.write = serialConsoleWrite, .context = &com1`), added with `logAddConsole`. `logReplay` prints every line the ring holds on a console that need not be the log's, whatever its level, but a range of them: the panic screen's. Two hooks are optional: `level`, told each line's level just before it (the dropped notice's is a warning), so the screen colours by level; and `flush`, told once a pass has sent it lines, and after raw text, so the screen draws a batch at once. A program's bytes (`write` to fds 0-2, `syscalls.md`) go by `logWriteText`: not kept, as a tty's output is not in Linux's dmesg, in LOG_INFO's colour; it waits to be the printing core, prints the lines waiting, the text, then lets go and prints what came meanwhile, so text and lines never split each other. Each keeps its own cursor:

- **Added later, it replays the ring**, as Linux's `CON_PRINTBUFFER`: the screen console shows the boot's lines from before it started.
- **Behind by more than the ring holds**, it prints `** N log lines dropped **`, as Linux's `** N printk messages dropped **`, and goes on from the oldest kept.
- **A console that logs while it writes** (an interrupt handler, later) does not recurse: the new line is kept and printed after the line in hand, the pass over the consoles repeating until no line was added.
- Added twice, a console is moved to the end and replays once; `logRemoveConsole` takes one out.
- **Many cores at once:** the ring is under `bufferLock`, a spinlock taken with interrupts off around copying one record in or out, never while printing. The consoles are printed by one core at a time, the one that set `printing` (Linux's console lock): a core finding another printing leaves its line in the ring and goes on, and the printing core prints it before it lets go. After letting go it looks once more, as Linux's `console_unlock` retries, so a line kept in that moment is not left waiting. No core waits on a slow console but the one printing, and lines never interleave. `logAddConsole` and `logRemoveConsole` wait until no core prints. `logSync` waits for the printing core to let go, then prints what is left, as Linux's `pr_flush`: a boot test's pass syncs before it ends QEMU, or a line left to a core still printing is lost (`boot-backtrace-test` lost its last line so once). A panic frees both, as Linux's `zap_locks`, so a core stopped holding one cannot hang it. Tests: `tests/log_cores_test.c`, on threads.

`kernelMain` adds the serial console first and logs `boot: serial console on COM1 at 115200 baud`, or, with no port, a warning kept for the screen console. Once the hand-over is read it adds the screen console (`docs/architecture/console.md`) and logs `boot: screen console: 160x50 cells of 8x16`.

## The serial port

`src/log/serial.h`: a 16550, the PC's COM ports. Sending is polled, as Linux's earlyprintk; receiving is by interrupt, for the serial commands (`docs/architecture/commands.md`). `kernelMain` starts COM1 (`0x3F8`, ISA IRQ 4) at 115200 first thing, as the log's first console (`serialConsoleWrite`).

| Call | Does |
|---|---|
| `serialStart(&port, base, baud)` | Interrupts off, the divisor, 8 data bits, no parity, 1 stop bit, FIFOs on and cleared, then the loopback check. 0, `-EINVAL` or `-ENODEV` |
| `serialWrite(&port, text, length)` | Exactly `length` bytes, each `\n` as `\r\n`; nothing on a port that is off |
| `serialInterruptWhenEmpty(&port, on)` | The transmitter-empty interrupt (IER bit 1) and OUT2 on, or both off; nothing on a port that is off. Used once at boot to prove an IOAPIC line (`docs/architecture/apic.md`) |
| `serialInterruptOnReceive(&port, on)` | The received-data interrupt (IER bit 0, Linux's `UART_IER_RDI`) and OUT2 on, or both off; nothing on a port that is off |
| `serialRead(&port, &byte)` | The next received byte: `SERIAL_BYTE`; `SERIAL_BAD` for one that came with a break, a framing or parity error, or after an overrun (Linux's `UART_LSR_BRK_ERROR_BITS`), read so the next can come; `SERIAL_NOTHING` when none waits or the port is off |

- **The rate:** the divisor is `115200 / baud`, set with the divisor latch; a rate that is 0, above 115200, not 115200 over a whole number, or needing a divisor past 16 bits (1 baud) is refused with `-EINVAL` before the chip is touched.
- **The check:** in loopback the chip must give back `0xAE` and `0x51`; an empty bus reads `0xFF`, and two opposite patterns catch a line stuck at either value. A port failing it is `-ENODEV` and off.
- **The modem lines:** data terminal ready and request to send (`0x03`), as Linux's. OUT2 (`0x08`), which lets the port interrupt on a PC, is on only while an interrupt is wanted: the boot's IOAPIC check, then the serial commands when they listen.
- **The receive FIFO** interrupts at 8 bytes (FCR `0x87`), as Linux's `uart_config` for the 16550A, leaving room for 8 more before the 16-byte FIFO overruns; with fewer waiting, the chip's timeout interrupts after about 4 bytes' time, so a single typed byte comes at once.
- **Errors kept:** a read of the line status clears its error bits, and sending polls it; the poll keeps any it sees in `savedErrors` for the next received byte, as Linux's `lsr_saved_flags`, so a bad byte is never taken as good because a log line was being sent.
- **Each byte** waits for line status bit 5 (transmit holding register empty), at most `SERIAL_TRANSMIT_POLLS` reads (`0xFFFF`, Linux's). A transmitter that never gets ready turns the port off: one byte's polls, then nothing, so a dead port neither hangs the kernel nor slows every later line.
- **State:** a `struct SerialPort` per port, its base, whether it works and the saved errors; COM1's is `kernelMain`'s. No lock of its own: only the core printing the log sends, or a panic, and only the line's core receives; the chip's sending and receiving registers are separate, and the saved errors are changed atomically.

Tests: `tests/log_test.c`, `tests/log_buffer_test.c`, and `tests/serial_test.c` against the fake 16550 (`docs/architecture/tests.md`).

## Deferred lines

An NMI or a machine check may come in the middle of a write to the log, so it may not write it: an NMI writes to a `struct DeferredLog` (`src/log/deferred.h`) instead, Linux's old `printk_nmi` buffers. A machine check keeps whole records instead, printed once it has returned (`docs/architecture/mce.md`).

- **Two rings,** each a `struct Log` with no console, halves of the storage given; lines go to the active one, stamped by the kernel log's clock.
- **Batches:** the writer marks each batch of lines from `deferredLogBegin` to `deferredLogEnd` (one atomic store each), so a core copying from elsewhere never reads a half-written one.
- **The copy** (`deferredLogFlush`) switches the active ring first, one store, then copies the other into the kernel's log with each line's own time and level (`logWriteRecord`), after `** N log lines dropped **` when the ring filled, and empties it. An NMI in the middle of a copy writes only the new ring, so its line is neither lost nor torn; it comes with the next copy.
- **Each deferred log has one writing context, on one core,** whose irq work copies it once the NMI has returned (`docs/architecture/nmi.md`).
- **Another core copies it** when its own never will, a core stuck with interrupts off: an NMI backtrace's requester, a panic (`deferredLogFlushFrom`). One core copies at a time (a claim, taken by exchange; the own core's copy leaves a log another is copying). The other core switches the rings, then waits for the writer's batch to end; past `DEFERRED_LOG_WAIT_NS` (10 ms, ours: a batch is microseconds) on either wait it switches back and gives up, the lines kept for a later copy.
- **In a panic,** no other core copies its own (they would print before the panic's lines); the panicking core copies its own deferred logs before its report (`deferredLogFlushCore`, no claim: the panic may have cut its own copy short), every other core's after its call trace (`deferredLogFlushOthers`).
- **The list** of every deferred log, which those copies walk, is pushed by one compare-exchange, as cores ready theirs at once while they start.
- **Cost:** a line's bytes twice, two atomic stores a batch; nothing while none is written.

## The panic

`panic(format, ...)` (`src/log/panic.h`) stops the kernel, saying why and how it got there, in the order of Linux's `vpanic()`:

1. Interrupts off. The first core to panic owns it (`panicClaim`, Linux's `panic_cpu`); a core panicking after it halts. With `panic_sys_info=all_bt`, every other core's NMI backtrace is taken into its deferred log, as it needs them running (`docs/architecture/stop.md`). Then every other core is stopped before any line is written, so none writes the log or a console once their locks are freed.
2. The log in panic mode (`logPanicMode`), as Linux's `console_verbose` and `console_flush_on_panic`: every line prints from here, unless the console level is 0, and even if a console was cut off mid-line. Then this core's own deferred lines, which came before the panic.
3. Every line an emergency, kept in the ring too, so the screen console replays it:

```
[    0.000000] Kernel panic - not syncing: test-panic on the command line
[    0.000000]       /\_/\
[    0.000000]      ( o.o )
[    0.000000]       > ^ <  __________
[    0.000000]      /     \|[ kernel ]|  *nudge*
[    0.000000]   ==(__|__)==============.
[    0.000000]                          |   [ kernel ]
[    0.000000]                          |         \
[    0.000000]                          |       *crash*
[    0.000000] Call trace:
[    0.000000]  #0 ffffffffbe16fb05 runPanicTests+0x135/0x20e
[    0.000000]  #1 ffffffffbe16f65e kernelMainOnOwnStack+0x84e/0xaf8
[    0.000000]  #2 ffffffffbe16edb5 kernelMain+0x635/0x637
[    0.000000] Kernel Offset: 0x3e16b000 from 0xffffffff80000000 (relocation range: 0xffffffff80000000-0xffffffffffffffff)
[    0.000000] ---[ end Kernel panic - not syncing: test-panic on the command line ]---
```

4. After the call trace, Linux's lines around the other cores' backtraces when asked (`Sending NMI from CPU 0 to CPUs 1-3:`), then every other core's deferred lines; then `Shutting down cpus with NMI` when the stop needed one. Linux prints the backtraces before its stop too, so its order is the same. Then Linux's `Kernel Offset` line (its `dump_kernel_offset`, a panic notifier): how far the loader slid the kernel (KASLR, `docs/research/KASLR.md`), `codeStart` less `KERNEL_VIRTUAL_BASE`, printed even at 0, where Linux says `disabled`, as a slide of 0 may be Limine's draw. It shows on the panic screen too, so a photo of a real machine's names its frames.
5. With a screen console, the panic screen, drawn after the call trace and before the end line, as Linux's drm_panic; it takes the screen off the log (`docs/architecture/console.md`).
6. Under the boot tests' `test-exit`, QEMU ends with `0x30`; then the core halts for good.

- **The cat** (the user's idea) pushes the kernel off a table, plain ASCII for any serial terminal; the panic screen draws a pixel-art one instead.
- **The call trace** is the return addresses, nearest first, at most `PANIC_FRAMES_MAX` (32), each named as Linux's `%pB` names it: the address less 1 looked up in the kernel's symbols (`docs/architecture/symbols.md`), as a call that is a function's last instruction returns to the next function's first byte (runPanicTests+0x47/0x47 above: the call to `panic` ends it); then name+0xoffset/0xsize, the offset of the address itself. An address no symbol holds keeps only its number. File and line: `addr2line -f -e build/whisker.elf <address - offset - 1>` (MSYS2's), the offset the `Kernel Offset` line's, as the file holds link addresses.
- **The walk** (`src/arch/frames.h`) follows the frame pointers the kernel keeps (`-fno-omit-frame-pointer -mno-omit-leaf-frame-pointer`; Clang keeps them on this target anyway, the flags make it a promise). It reads a frame only when both its words lie between the panic's own frame (`panicFrom`'s given one: a fault's, so the trace starts at the faulting function's caller, `docs/architecture/interrupts.md`) and the stack's top: `kernelMain`'s frame on the loader's stack, then the top of whichever of the panicking core's own stacks holds the frame (`exceptionsStackTop`, its task stack or an IST stack, `docs/architecture/interrupts.md`), so a panic on any core walks its own. On the boot core that is the kernel's own boot stack, where `cpuSwitchStack` zeroes the frame pointer so the walk ends at `kernelMainOnOwnStack`'s frame, and stops at a misaligned frame, a return address outside the kernel's code (`kernelCodeStart`, `kernelCodeEnd`, the linker script's), a caller's frame not above its callee's, or 32 frames. So a broken stack ends the trace instead of faulting, and the loader's frames, past `kernelMain`'s, are never read: Limine promises nothing about `rbp` at entry.
- **A panic in the panic** (a console that panics, the log broken) writes `Kernel panic in the panic: <format>` unformatted, in one write straight to the consoles (`logWriteRaw`), as FreeBSD prints a nested panic's message raw; a third just stops. The message is formatted into a static buffer, as Linux's, since the stack may be nearly full.
- **What else a panic shows,** Linux's `panic_sys_info=` (names, comma-separated, replacing what was set; an unknown name skipped, the first empty one ending the list, as its `sys_info_parse_param`), and its deprecated `panic_print=` (a number; `Kernel: The 'panic_print' parameter is now deprecated. Please use 'panic_sys_info' and 'panic_console_replay' instead.` once, at info level), both also as `sysctl.kernel.*`. Only `all_bt` (`0x40`) acts yet: the others need tasks, timers, locks and tracing not built.
- **The walk and the call trace** are shared with the NMI backtrace's `show_regs` (`panicWalk`, `panicWriteCallTrace`).
- **`panicSetup`** gives it the code's bounds, the stack's top and the lookup of each core's own, the backtrace's hooks, the kernel's symbols once the hand-over is read, the panic screen once the screen console runs, and the QEMU switch; `kernelMain` calls it first, again with the symbols once the hand-over is read, again with the screen and the QEMU switch once the screen console runs, and with the stop of the other cores before they start. A hand-over the kernel cannot run on is a panic.

Tests: `tests/panic_test.c` (the report), `tests/panic_screen_test.c` (the report on the panic screen), `tests/frames_test.c` (the walk on made-up stacks), and the boot tests `boot-panic-test`, `boot-nested-panic-test`, `boot-panic-stop-test` and `boot-panic-backtrace-test` (`docs/architecture/boot-tests.md`); the deferred lines: `tests/deferred_log_test.c`.
