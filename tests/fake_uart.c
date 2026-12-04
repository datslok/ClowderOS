#include "fake_uart.h"

// The 16550's registers, from its base (docs/research/LOGGING.md); the divisor latch bit of line control swaps the
// first two for the divisor's bytes.
enum {
    DATA = 0,
    INTERRUPT_ENABLE = 1,
    FIFO_CONTROL = 2,
    LINE_CONTROL = 3,
    MODEM_CONTROL = 4,
    LINE_STATUS = 5,
};
static constexpr uint8_t DIVISOR_LATCH = 0x80;
static constexpr uint8_t LOOPBACK = 0x10;
static constexpr uint8_t TRANSMIT_EMPTY = 0x60; // holding register and shift register both empty
static constexpr uint8_t DATA_READY = 0x01;
static constexpr uint8_t NOTHING_ANSWERS = 0xFF;

struct FakeUart fakeUart;

void fakeUartReset(uint16_t base) {
    fakeUart = (struct FakeUart){
        .base = base, .present = true, .loopbackWorks = true, .loopbackStuckAt = -1, .loopbackByte = -1};
}

static bool latched(void) {
    return (fakeUart.lineControl & DIVISOR_LATCH) != 0;
}

// The waiting byte's data-ready bit and its errors, as a 16550 shows those of the byte at its FIFO's head; the read
// clears the errors, as the chip's.
static uint8_t receiveStatus(void) {
    if (fakeUart.receivedNext == fakeUart.receivedCount) {
        return 0;
    }
    uint8_t errors = fakeUart.receivedErrors[fakeUart.receivedNext];
    fakeUart.receivedErrors[fakeUart.receivedNext] = 0;
    return DATA_READY | errors;
}

void fakeUartReceive(const char *text, uint8_t errors) {
    for (; *text != '\0' && fakeUart.receivedCount < FAKE_UART_RECEIVE_MAX; text++) {
        fakeUart.receivedErrors[fakeUart.receivedCount] = errors;
        fakeUart.received[fakeUart.receivedCount++] = (uint8_t)*text;
    }
}

bool fakeUartClaims(uint16_t port) {
    return fakeUart.present && port >= fakeUart.base && port <= fakeUart.base + 7;
}

uint8_t fakeUartRead(uint16_t port) {
    if (!fakeUartClaims(port)) {
        return NOTHING_ANSWERS;
    }
    switch (port - fakeUart.base) {
    case DATA: {
        if (latched()) {
            return fakeUart.divisorLow;
        }
        if ((fakeUart.modemControl & LOOPBACK) == 0 && fakeUart.receivedNext < fakeUart.receivedCount) {
            return fakeUart.received[fakeUart.receivedNext++];
        }
        int byte = fakeUart.loopbackStuckAt >= 0 ? fakeUart.loopbackStuckAt : fakeUart.loopbackByte;
        fakeUart.loopbackByte = -1;
        return byte < 0 ? 0 : (uint8_t)byte;
    }
    case INTERRUPT_ENABLE:
        return latched() ? fakeUart.divisorHigh : fakeUart.interruptEnable;
    case LINE_CONTROL:
        return fakeUart.lineControl;
    case MODEM_CONTROL:
        return fakeUart.modemControl;
    case LINE_STATUS:
        fakeUart.lineStatusReads++;
        if (fakeUart.transmitStuck) {
            return receiveStatus();
        }
        if (fakeUart.busyLeft > 0) {
            fakeUart.busyLeft--;
            return receiveStatus();
        }
        return TRANSMIT_EMPTY | receiveStatus();
    default:
        return 0;
    }
}

static void sendData(uint8_t value) {
    if ((fakeUart.modemControl & LOOPBACK) != 0) {
        fakeUart.loopbackByte = fakeUart.loopbackWorks ? value : -1;
        return;
    }
    if (fakeUart.transmitStuck || fakeUart.busyLeft > 0) {
        fakeUart.overruns++;
        return;
    }
    if (fakeUart.sentCount < FAKE_UART_SENT_MAX) {
        fakeUart.sent[fakeUart.sentCount++] = (char)value;
    }
    fakeUart.busyLeft = fakeUart.busyPolls;
}

void fakeUartWrite(uint16_t port, uint8_t value) {
    if (!fakeUartClaims(port)) {
        return;
    }
    switch (port - fakeUart.base) {
    case DATA:
        if (latched()) {
            fakeUart.divisorLow = value;
        } else {
            sendData(value);
        }
        break;
    case INTERRUPT_ENABLE:
        if (latched()) {
            fakeUart.divisorHigh = value;
        } else {
            fakeUart.interruptEnable = value;
        }
        break;
    case FIFO_CONTROL:
        fakeUart.fifoControl = value;
        break;
    case LINE_CONTROL:
        fakeUart.lineControl = value;
        break;
    case MODEM_CONTROL:
        fakeUart.modemControl = value;
        break;
    default:
        break;
    }
}
