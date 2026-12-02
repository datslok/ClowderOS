#include "log/serial.h"

#include "arch/io.h"
#include "lib/errno.h"

// The 16550's registers, from its base; with the divisor latch on, the first two hold the divisor's bytes.
enum {
    REGISTER_DATA = 0,
    REGISTER_INTERRUPT_ENABLE = 1,
    REGISTER_FIFO_CONTROL = 2,
    REGISTER_LINE_CONTROL = 3,
    REGISTER_MODEM_CONTROL = 4,
    REGISTER_LINE_STATUS = 5,
};

static constexpr uint8_t LINE_DIVISOR_LATCH = 0x80;
static constexpr uint8_t LINE_EIGHT_BITS_NO_PARITY_ONE_STOP = 0x03;
// On, both queues cleared, the receive interrupt at 14 bytes: the OSDev wiki's and most drivers' choice.
static constexpr uint8_t FIFO_ON_CLEARED_14_BYTES = 0xC7;
// Data terminal ready and request to send, as Linux's earlyprintk; OUT2, which lets the port interrupt on a PC, stays
// off but while an interrupt is wanted.
static constexpr uint8_t MODEM_READY = 0x03;
static constexpr uint8_t MODEM_OUT2 = 0x08;
static constexpr uint8_t INTERRUPT_TRANSMIT_EMPTY = 0x02;
static constexpr uint8_t MODEM_LOOPBACK = 0x10 | MODEM_READY;
static constexpr uint8_t STATUS_TRANSMIT_READY = 0x20;
// Two bytes sent to itself: an empty bus reads 0xFF, and two opposite patterns rule out a line stuck at either value.
static constexpr uint8_t LOOPBACK_PATTERNS[] = {0xAE, 0x51};

static void writeRegister(const struct SerialPort *port, int reg, uint8_t value) {
    portWriteByte((uint16_t)(port->base + reg), value);
}

static uint8_t readRegister(const struct SerialPort *port, int reg) {
    return portReadByte((uint16_t)(port->base + reg));
}

static bool loopbackAnswers(const struct SerialPort *port) {
    writeRegister(port, REGISTER_MODEM_CONTROL, MODEM_LOOPBACK);
    for (size_t i = 0; i < sizeof(LOOPBACK_PATTERNS); i++) {
        writeRegister(port, REGISTER_DATA, LOOPBACK_PATTERNS[i]);
        if (readRegister(port, REGISTER_DATA) != LOOPBACK_PATTERNS[i]) {
            return false;
        }
    }
    writeRegister(port, REGISTER_MODEM_CONTROL, MODEM_READY);
    return true;
}

int serialStart(struct SerialPort *port, uint16_t base, uint32_t baud) {
    *port = (struct SerialPort){.base = base, .working = false};
    if (baud == 0 || baud > SERIAL_BAUD_MAX || SERIAL_BAUD_MAX % baud != 0 || SERIAL_BAUD_MAX / baud > UINT16_MAX) {
        return -EINVAL;
    }
    uint32_t divisor = SERIAL_BAUD_MAX / baud;
    writeRegister(port, REGISTER_INTERRUPT_ENABLE, 0);
    writeRegister(port, REGISTER_LINE_CONTROL, LINE_DIVISOR_LATCH);
    writeRegister(port, REGISTER_DATA, (uint8_t)divisor);
    writeRegister(port, REGISTER_INTERRUPT_ENABLE, (uint8_t)(divisor >> 8));
    writeRegister(port, REGISTER_LINE_CONTROL, LINE_EIGHT_BITS_NO_PARITY_ONE_STOP);
    writeRegister(port, REGISTER_FIFO_CONTROL, FIFO_ON_CLEARED_14_BYTES);
    if (!loopbackAnswers(port)) {
        return -ENODEV;
    }
    port->working = true;
    return 0;
}

// Waits for room to send, at most SERIAL_TRANSMIT_POLLS reads; a port that never has room is turned off.
static bool transmitterReady(struct SerialPort *port) {
    for (uint32_t poll = 0; poll < SERIAL_TRANSMIT_POLLS; poll++) {
        if ((readRegister(port, REGISTER_LINE_STATUS) & STATUS_TRANSMIT_READY) != 0) {
            return true;
        }
    }
    port->working = false;
    return false;
}

static void sendByte(struct SerialPort *port, char byte) {
    if (port->working && transmitterReady(port)) {
        writeRegister(port, REGISTER_DATA, (uint8_t)byte);
    }
}

void serialWrite(struct SerialPort *port, const char *text, size_t length) {
    for (size_t i = 0; i < length; i++) {
        if (text[i] == '\n') {
            sendByte(port, '\r');
        }
        sendByte(port, text[i]);
    }
}

void serialInterruptWhenEmpty(struct SerialPort *port, bool on) {
    if (!port->working) {
        return;
    }
    writeRegister(port, REGISTER_MODEM_CONTROL, on ? MODEM_READY | MODEM_OUT2 : MODEM_READY);
    writeRegister(port, REGISTER_INTERRUPT_ENABLE, on ? INTERRUPT_TRANSMIT_EMPTY : 0);
}

void serialConsoleWrite(void *port, const char *text, size_t length) {
    serialWrite(port, text, length);
}
