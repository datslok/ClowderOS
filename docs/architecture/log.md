# The log

Covers: `src/log/`

How the kernel tells what it does: lines with Linux's levels, kept in a ring, printed on the serial console; the panic and the screen console come with the rest of phase 1. Why it is built so, with sources: `docs/research/LOGGING.md`.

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
- **Printed** as Linux's: `[    1.000250] boot: memory map: 33 regions`, seconds and microseconds since boot from the log's `clock_ns`. There is no clock until phase 3, so the time is 0, as Linux's first lines (rule 8: the clock interface will set it; tests set a fake one).
- **Filtered when printed, not when kept:** a line prints when its level is below the console level, Linux's `console_loglevel`: 7 by default (`LOG_CONSOLE_LEVEL_DEFAULT`, all but debug), 4 for `quiet`, 10 for `debug`. Set from the command line with the settings step.

## The ring

`src/log/buffer.h`, Linux's printk buffer in small: every line is kept as a record (time, level, length, text; an 11-byte header), end to end in `LOG_BUFFER_SIZE` (64 KiB) of static memory, wrapping at its end. Full, the oldest records go. Each record has a sequence number, counting every line since boot.

- **Ready before any code runs:** `kernelLog` is set up statically, so lines logged before a console exists wait in the ring.
- **Readers keep a cursor** (the next sequence and its offset). A cursor whose record was dropped jumps to the oldest kept and counts what it missed.
- **Cost:** a line costs its length once into the ring and once out to each console, plus a header read for each record it drops; nothing runs while nothing is logged.

## Consoles

A `struct LogConsole` is a write function and its context (`.write = serialConsoleWrite, .context = &com1`), added with `logAddConsole`. Each keeps its own cursor:

- **Added later, it replays the ring**, as Linux's `CON_PRINTBUFFER`: the screen console will show the boot's lines.
- **Behind by more than the ring holds**, it prints `** N log lines dropped **`, as Linux's `** N printk messages dropped **`, and goes on from the oldest kept.
- **A console that logs while it writes** (an interrupt handler, later) does not recurse: the new line is kept and printed after the line in hand, the pass over the consoles repeating until no line was added.
- Added twice, a console is moved to the end and replays once; `logRemoveConsole` takes one out.
- **No lock yet:** one core. With more, one spinlock with interrupts off, never taken by a panic.

`kernelMain` adds the serial console first and logs `boot: serial console on COM1 at 115200 baud`, or, with no port, a warning kept for the screen console.

## The serial port

`src/log/serial.h`: a 16550, the PC's COM ports, polled with no interrupts, as Linux's earlyprintk. `kernelMain` starts COM1 (`0x3F8`) at 115200 first thing, as the log's first console (`serialConsoleWrite`).

| Call | Does |
|---|---|
| `serialStart(&port, base, baud)` | Interrupts off, the divisor, 8 data bits, no parity, 1 stop bit, FIFOs on and cleared (14-byte trigger), then the loopback check. 0, `-EINVAL` or `-ENODEV` |
| `serialWrite(&port, text, length)` | Exactly `length` bytes, each `\n` as `\r\n`; nothing on a port that is off |

- **The rate:** the divisor is `115200 / baud`, set with the divisor latch; a rate that is 0, above 115200, not 115200 over a whole number, or needing a divisor past 16 bits (1 baud) is refused with `-EINVAL` before the chip is touched.
- **The check:** in loopback the chip must give back `0xAE` and `0x51`; an empty bus reads `0xFF`, and two opposite patterns catch a line stuck at either value. A port failing it is `-ENODEV` and off.
- **The modem lines:** data terminal ready and request to send (`0x03`), as Linux's. OUT2, which lets the port interrupt on a PC, stays off until the port gets interrupts.
- **Each byte** waits for line status bit 5 (transmit holding register empty), at most `SERIAL_TRANSMIT_POLLS` reads (`0xFFFF`, Linux's). A transmitter that never gets ready turns the port off: one byte's polls, then nothing, so a dead port neither hangs the kernel nor slows every later line.
- **State:** a `struct SerialPort` per port, its base and whether it works; COM1's is `kernelMain`'s. No lock yet: one core.

Tests: `tests/log_test.c`, `tests/log_buffer_test.c`, and `tests/serial_test.c` against the fake 16550 (`docs/architecture/tests.md`).
