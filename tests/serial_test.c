#include <string.h>

#include "fake_uart.h"
#include "lib/errno.h"
#include "log/serial.h"
#include "test.h"

// The 16550's registers and bits (docs/research/LOGGING.md; Linux's arch/x86/kernel/early_printk.c, the OSDev wiki's
// "Serial Ports").
static constexpr uint8_t EIGHT_BITS_NO_PARITY_ONE_STOP = 0x03;
static constexpr uint8_t FIFOS_ON_CLEARED_8_BYTES = 0x87;
static constexpr uint8_t DATA_TERMINAL_READY_REQUEST_TO_SEND = 0x03;

static struct SerialPort startedPort(void) {
    struct SerialPort port;
    REQUIRE_EQUAL(serialStart(&port, SERIAL_COM1, SERIAL_BAUD_DEFAULT), 0);
    return port;
}

static void sendText(struct SerialPort *port, const char *text) {
    serialWrite(port, text, strlen(text));
}

// The sent bytes as text, to compare whole.
static const char *sentText(void) {
    static char text[FAKE_UART_SENT_MAX + 1];
    memcpy(text, fakeUart.sent, fakeUart.sentCount);
    text[fakeUart.sentCount] = '\0';
    return text;
}

// Firmware may leave the port's interrupts on; the kernel has no handler for them yet.
TEST(aPortStartsAt115200EightBitsNoParityOneStop) {
    fakeUartReset(SERIAL_COM1);
    fakeUart.interruptEnable = 0x0F;
    struct SerialPort port = startedPort();
    CHECK_EQUAL(port.working, true);
    CHECK_EQUAL(fakeUart.divisorLow, 1);
    CHECK_EQUAL(fakeUart.divisorHigh, 0);
    CHECK_EQUAL(fakeUart.lineControl, EIGHT_BITS_NO_PARITY_ONE_STOP);
    CHECK_EQUAL(fakeUart.interruptEnable, 0);
    CHECK_EQUAL(fakeUart.fifoControl, FIFOS_ON_CLEARED_8_BYTES);
    CHECK_EQUAL(fakeUart.modemControl, DATA_TERMINAL_READY_REQUEST_TO_SEND);
}

// The divisor is 115200 over the rate, split over two registers.
TEST(slowerRatesSetTheirDivisor) {
    struct SerialPort port;
    fakeUartReset(SERIAL_COM1);
    CHECK_EQUAL(serialStart(&port, SERIAL_COM1, 9600), 0);
    CHECK_EQUAL(fakeUart.divisorLow, 12);
    CHECK_EQUAL(fakeUart.divisorHigh, 0);
    fakeUartReset(SERIAL_COM1);
    CHECK_EQUAL(serialStart(&port, SERIAL_COM1, 300), 0);
    CHECK_EQUAL(fakeUart.divisorLow, 0x80);
    CHECK_EQUAL(fakeUart.divisorHigh, 1);
}

// Refused before touching the chip: no rate but 115200 over a whole number exists, and 0 would divide by zero.
TEST(aRateTheChipCannotMakeIsRefused) {
    struct SerialPort port;
    const uint32_t rates[] = {0, 7000, 230400, 115201, 1};
    for (size_t i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) {
        fakeUartReset(SERIAL_COM1);
        CHECK_EQUAL(serialStart(&port, SERIAL_COM1, rates[i]), -EINVAL);
        CHECK_EQUAL(port.working, false);
        CHECK_EQUAL(fakeUart.lineControl, 0);
    }
}

// The divisor register is 16 bits: 2 baud's 57600 fits; 1 baud's 115200 does not and is refused (the test above).
TEST(aDivisorUpToSixteenBitsIsSet) {
    struct SerialPort port;
    fakeUartReset(SERIAL_COM1);
    CHECK_EQUAL(serialStart(&port, SERIAL_COM1, 2), 0);
    CHECK_EQUAL(fakeUart.divisorLow, 0x00);
    CHECK_EQUAL(fakeUart.divisorHigh, 0xE1);
}

TEST(aMissingPortIsFoundAndTurnedOff) {
    fakeUartReset(SERIAL_COM1);
    fakeUart.present = false;
    struct SerialPort port;
    CHECK_EQUAL(serialStart(&port, SERIAL_COM1, SERIAL_BAUD_DEFAULT), -ENODEV);
    CHECK_EQUAL(port.working, false);
    sendText(&port, "lost");
    CHECK_EQUAL(fakeUart.lineStatusReads, (size_t)0);
}

TEST(aPortWhoseLoopbackFailsIsTurnedOff) {
    fakeUartReset(SERIAL_COM1);
    fakeUart.loopbackWorks = false;
    struct SerialPort port;
    CHECK_EQUAL(serialStart(&port, SERIAL_COM1, SERIAL_BAUD_DEFAULT), -ENODEV);
    CHECK_EQUAL(port.working, false);
    sendText(&port, "lost");
    CHECK_EQUAL(fakeUart.sentCount, (size_t)0);
}

// A line stuck at one value gives back that value whatever was sent: both patterns are checked, so either value fails.
TEST(aLineStuckAtOneValueIsTurnedOff) {
    const int stuckValues[] = {0xAE, 0x51, 0x00};
    for (size_t i = 0; i < sizeof(stuckValues) / sizeof(stuckValues[0]); i++) {
        fakeUartReset(SERIAL_COM1);
        fakeUart.loopbackStuckAt = stuckValues[i];
        struct SerialPort port;
        CHECK_EQUAL(serialStart(&port, SERIAL_COM1, SERIAL_BAUD_DEFAULT), -ENODEV);
    }
}

// The check leaves loopback, so what is written next goes out on the line.
TEST(textIsSentByteForByteAfterTheCheck) {
    fakeUartReset(SERIAL_COM1);
    struct SerialPort port = startedPort();
    sendText(&port, "Whisker");
    CHECK_EQUAL(sentText(), "Whisker");
}

TEST(aNewlineGoesOutAsCarriageReturnAndNewline) {
    fakeUartReset(SERIAL_COM1);
    struct SerialPort port = startedPort();
    sendText(&port, "a\nb\n");
    CHECK_EQUAL(sentText(), "a\r\nb\r\n");
}

// Only length bytes are sent: the text need not end in '\0', and a '\0' inside is sent too.
TEST(exactlyLengthBytesAreSent) {
    fakeUartReset(SERIAL_COM1);
    struct SerialPort port = startedPort();
    serialWrite(&port, "abcdef", 3);
    serialWrite(&port, "x\0y", 3);
    CHECK_EQUAL(fakeUart.sentCount, (size_t)6);
    CHECK_EQUAL(memcmp(fakeUart.sent, "abcx\0y", 6), 0);
}

// A byte written while the transmitter is busy is lost on a real chip.
TEST(eachByteWaitsForTheTransmitter) {
    fakeUartReset(SERIAL_COM1);
    struct SerialPort port = startedPort();
    fakeUart.busyPolls = 3;
    sendText(&port, "abc\n");
    CHECK_EQUAL(fakeUart.overruns, (size_t)0);
    CHECK_EQUAL(sentText(), "abc\r\n");
}

// A dead transmitter costs one byte's polls, then the port is off: later lines cost nothing and the kernel goes on.
TEST(aStuckTransmitterTurnsThePortOff) {
    fakeUartReset(SERIAL_COM1);
    struct SerialPort port = startedPort();
    fakeUart.transmitStuck = true;
    size_t pollsBefore = fakeUart.lineStatusReads;
    sendText(&port, "abc");
    CHECK_EQUAL(fakeUart.lineStatusReads - pollsBefore, (size_t)SERIAL_TRANSMIT_POLLS);
    CHECK_EQUAL(port.working, false);
    CHECK_EQUAL(fakeUart.overruns, (size_t)0);
    sendText(&port, "more");
    CHECK_EQUAL(fakeUart.lineStatusReads - pollsBefore, (size_t)SERIAL_TRANSMIT_POLLS);
}

// A chip that answers at another address is not this port.
TEST(aPortAtAnotherAddressIsNotThisOne) {
    fakeUartReset(0x2F8);
    struct SerialPort port;
    CHECK_EQUAL(serialStart(&port, SERIAL_COM1, SERIAL_BAUD_DEFAULT), -ENODEV);
    fakeUartReset(0x2F8);
    CHECK_EQUAL(serialStart(&port, 0x2F8, SERIAL_BAUD_DEFAULT), 0);
    sendText(&port, "two");
    CHECK_EQUAL(sentText(), "two");
}

// IER's transmitter-empty bit, and OUT2, which a PC's board needs to pass the port's interrupt on.
static constexpr uint8_t TRANSMIT_EMPTY_INTERRUPT = 0x02;
static constexpr uint8_t OUT2 = 0x08;

TEST(theTransmitterEmptyInterruptTurnsOnWithOut2) {
    fakeUartReset(SERIAL_COM1);
    struct SerialPort port = startedPort();
    serialInterruptWhenEmpty(&port, true);
    CHECK_EQUAL(fakeUart.interruptEnable, TRANSMIT_EMPTY_INTERRUPT);
    CHECK_EQUAL(fakeUart.modemControl, DATA_TERMINAL_READY_REQUEST_TO_SEND | OUT2);
}

TEST(theTransmitterEmptyInterruptTurnsOff) {
    fakeUartReset(SERIAL_COM1);
    struct SerialPort port = startedPort();
    serialInterruptWhenEmpty(&port, true);
    serialInterruptWhenEmpty(&port, false);
    CHECK_EQUAL(fakeUart.interruptEnable, 0);
    CHECK_EQUAL(fakeUart.modemControl, DATA_TERMINAL_READY_REQUEST_TO_SEND);
}

TEST(aPortThatIsOffTakesNoInterrupt) {
    fakeUartReset(SERIAL_COM1);
    fakeUart.present = false;
    struct SerialPort port;
    serialStart(&port, SERIAL_COM1, SERIAL_BAUD_DEFAULT);
    fakeUart.present = true;
    serialInterruptWhenEmpty(&port, true);
    CHECK_EQUAL(fakeUart.interruptEnable, 0);
}

// IER's received-data bit (Linux's UART_IER_RDI), with OUT2.
static constexpr uint8_t RECEIVED_DATA_INTERRUPT = 0x01;
// The line status bits Linux's 8250 flags a byte by: overrun, parity, framing, break (UART_LSR_BRK_ERROR_BITS).
static constexpr uint8_t FRAMING_ERROR = 0x08;
static constexpr uint8_t BREAK = 0x10;

TEST(theReceivedDataInterruptTurnsOnWithOut2AndOff) {
    fakeUartReset(SERIAL_COM1);
    struct SerialPort port = startedPort();
    serialInterruptOnReceive(&port, true);
    CHECK_EQUAL(fakeUart.interruptEnable, RECEIVED_DATA_INTERRUPT);
    CHECK_EQUAL(fakeUart.modemControl, DATA_TERMINAL_READY_REQUEST_TO_SEND | OUT2);
    serialInterruptOnReceive(&port, false);
    CHECK_EQUAL(fakeUart.interruptEnable, 0);
    CHECK_EQUAL(fakeUart.modemControl, DATA_TERMINAL_READY_REQUEST_TO_SEND);
}

TEST(receivedBytesAreReadInOrderThenNothing) {
    fakeUartReset(SERIAL_COM1);
    struct SerialPort port = startedPort();
    fakeUartReceive("ok", 0);
    uint8_t byte = 0;
    CHECK_EQUAL(serialRead(&port, &byte), SERIAL_BYTE);
    CHECK_EQUAL(byte, 'o');
    CHECK_EQUAL(serialRead(&port, &byte), SERIAL_BYTE);
    CHECK_EQUAL(byte, 'k');
    CHECK_EQUAL(serialRead(&port, &byte), SERIAL_NOTHING);
}

// A byte that came with an error is read, so the next can come, and marked bad.
TEST(aByteWithALineErrorIsBad) {
    fakeUartReset(SERIAL_COM1);
    struct SerialPort port = startedPort();
    fakeUartReceive("x", FRAMING_ERROR);
    fakeUartReceive("y", BREAK);
    fakeUartReceive("z", 0);
    uint8_t byte = 0;
    CHECK_EQUAL(serialRead(&port, &byte), SERIAL_BAD);
    CHECK_EQUAL(serialRead(&port, &byte), SERIAL_BAD);
    CHECK_EQUAL(serialRead(&port, &byte), SERIAL_BYTE);
    CHECK_EQUAL(byte, 'z');
}

TEST(aPortThatIsOffReceivesNothing) {
    fakeUartReset(SERIAL_COM1);
    fakeUart.present = false;
    struct SerialPort port;
    serialStart(&port, SERIAL_COM1, SERIAL_BAUD_DEFAULT);
    fakeUart.present = true;
    fakeUartReceive("a", 0);
    uint8_t byte = 0;
    CHECK_EQUAL(serialRead(&port, &byte), SERIAL_NOTHING);
    serialInterruptOnReceive(&port, true);
    CHECK_EQUAL(fakeUart.interruptEnable, 0);
}

// A read of the line status clears its error bits; the transmitter's polls keep them for the byte, as Linux's
// lsr_saved_flags.
TEST(anErrorSeenWhileSendingStaysWithItsByte) {
    fakeUartReset(SERIAL_COM1);
    struct SerialPort port = startedPort();
    fakeUartReceive("x", FRAMING_ERROR);
    sendText(&port, "hi");
    uint8_t byte = 0;
    CHECK_EQUAL(serialRead(&port, &byte), SERIAL_BAD);
    fakeUartReceive("y", 0);
    CHECK_EQUAL(serialRead(&port, &byte), SERIAL_BYTE);
}
