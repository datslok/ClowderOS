# The log

Covers: `src/log/`

How the kernel tells what it does: for now the serial port; the levels, the log buffer, the panic and the screen console come with the rest of phase 1. Why it is built so, with sources: `docs/research/LOGGING.md`.

## The serial port

`src/log/serial.h`: a 16550, the PC's COM ports, polled with no interrupts, as Linux's earlyprintk. `kernelMain` starts COM1 (`0x3F8`) at 115200 first thing and writes `Whisker: serial port up`.

| Call | Does |
|---|---|
| `serialStart(&port, base, baud)` | Interrupts off, the divisor, 8 data bits, no parity, 1 stop bit, FIFOs on and cleared (14-byte trigger), then the loopback check. 0, `-EINVAL` or `-ENODEV` |
| `serialWrite(&port, text, length)` | Exactly `length` bytes, each `\n` as `\r\n`; nothing on a port that is off |

- **The rate:** the divisor is `115200 / baud`, set with the divisor latch; a rate that is 0, above 115200, not 115200 over a whole number, or needing a divisor past 16 bits (1 baud) is refused with `-EINVAL` before the chip is touched.
- **The check:** in loopback the chip must give back `0xAE` and `0x51`; an empty bus reads `0xFF`, and two opposite patterns catch a line stuck at either value. A port failing it is `-ENODEV` and off.
- **The modem lines:** data terminal ready and request to send (`0x03`), as Linux's. OUT2, which lets the port interrupt on a PC, stays off until the port gets interrupts.
- **Each byte** waits for line status bit 5 (transmit holding register empty), at most `SERIAL_TRANSMIT_POLLS` reads (`0xFFFF`, Linux's). A transmitter that never gets ready turns the port off: one byte's polls, then nothing, so a dead port neither hangs the kernel nor slows every later line.
- **State:** a `struct SerialPort` per port, its base and whether it works; COM1's is `kernelMain`'s. No lock yet: one core.

Tests: `tests/serial_test.c`, against the fake 16550 (`docs/architecture/tests.md`).
