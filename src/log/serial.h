// A 16550 serial port, the PC's COM ports: the log's first way out, as Linux's earlyprintk (docs/research/LOGGING.md).
// Polled, no interrupts. A port that fails its check, or whose transmitter stays busy, is turned off, so logging to
// it costs nothing and never hangs.
#pragma once

#include <stddef.h>
#include <stdint.h>

static constexpr uint16_t SERIAL_COM1 = 0x3F8;
static constexpr uint32_t SERIAL_BAUD_DEFAULT = 115200;
// The fastest rate, the chip's clock (1.8432 MHz) over 16: every rate is it divided by a whole number.
static constexpr uint32_t SERIAL_BAUD_MAX = 115200;
// How often a byte polls for the transmitter before the port is called dead: Linux's earlyprintk's 0xffff.
static constexpr uint32_t SERIAL_TRANSMIT_POLLS = 0xFFFF;

struct SerialPort {
    uint16_t base;
    bool working;
};

// Starts the port at base: interrupts off, the rate, 8 data bits, no parity, 1 stop bit, FIFOs on, then a loopback
// check. 0, or -EINVAL for a rate that is not 115200 divided by a whole number, or -ENODEV when no working chip
// answers; the port is off then.
int serialStart(struct SerialPort *port, uint16_t base, uint32_t baud);

// Sends text, each "\n" as "\r\n" as terminals expect. Nothing on a port that is off.
void serialWrite(struct SerialPort *port, const char *text, size_t length);

// The transmitter-empty interrupt on, with OUT2, which a PC's board needs to pass the port's interrupt on; or both
// off. Nothing on a port that is off. The boot proves an IOAPIC line with it (irq/lines.h); the port stays polled.
void serialInterruptWhenEmpty(struct SerialPort *port, bool on);

// serialWrite as a log console's write (log/log.h), its context the port.
void serialConsoleWrite(void *port, const char *text, size_t length);
