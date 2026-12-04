// A 16550 serial port, the PC's COM ports: the log's first way out, as Linux's earlyprintk (docs/research/LOGGING.md).
// Sending is polled. A port that fails its check, or whose transmitter stays busy, is turned off, so logging to it
// costs nothing and never hangs. Receiving is by interrupt, for the serial commands (init/commands.h).
#pragma once

#include <stddef.h>
#include <stdint.h>

static constexpr uint16_t SERIAL_COM1 = 0x3F8;
// COM1's ISA interrupt line on every PC since the first.
static constexpr unsigned SERIAL_COM1_IRQ = 4;
static constexpr uint32_t SERIAL_BAUD_DEFAULT = 115200;
// The fastest rate, the chip's clock (1.8432 MHz) over 16: every rate is it divided by a whole number.
static constexpr uint32_t SERIAL_BAUD_MAX = 115200;
// How often a byte polls for the transmitter before the port is called dead: Linux's earlyprintk's 0xffff.
static constexpr uint32_t SERIAL_TRANSMIT_POLLS = 0xFFFF;

struct SerialPort {
    uint16_t base;
    bool working;
    // Receive errors the transmitter's polls read (and so cleared), for the next received byte.
    uint8_t savedErrors;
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

// The received-data interrupt on, with OUT2, or both off. The receive FIFO interrupts at 8 bytes, as Linux's 16550A
// (UART_FCR_R_TRIG_10), or after 4 bytes' time with fewer waiting, so one typed byte comes at once. Nothing on a port
// that is off.
void serialInterruptOnReceive(struct SerialPort *port, bool on);

enum SerialReceived : uint8_t {
    SERIAL_NOTHING,
    SERIAL_BYTE,
    // A byte that came with a break, a framing or parity error, or after an overrun lost bytes (Linux's
    // UART_LSR_BRK_ERROR_BITS): read, so the next can come, and its value dropped.
    SERIAL_BAD,
};

// The next received byte, if one waits; SERIAL_NOTHING on a port that is off.
enum SerialReceived serialRead(struct SerialPort *port, uint8_t *byte);

// serialWrite as a log console's write (log/log.h), its context the port.
void serialConsoleWrite(void *port, const char *text, size_t length);
