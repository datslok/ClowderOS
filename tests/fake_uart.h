// A fake 16550 serial port for the tests, behind the fake port reads and writes (tests/fake_ports.c). It models
// what the driver relies on: the registers, the divisor latch, loopback, and a transmitter busy for a while after
// each byte. Reads of a port no device answers give 0xFF, as on a PC's bus.
#pragma once

#include <stddef.h>
#include <stdint.h>

static constexpr size_t FAKE_UART_SENT_MAX = 256;
static constexpr size_t FAKE_UART_RECEIVE_MAX = 256;

struct FakeUart {
    uint16_t base;
    bool present;        // false: no device answers at base
    bool loopbackWorks;  // false: loopback returns nothing, as a broken chip
    int loopbackStuckAt; // 0-255: loopback reads always give this byte, as a line stuck there; -1 off
    bool transmitStuck;  // true: the transmitter never becomes ready
    int busyPolls;       // after each byte, the line status reads busy this many times

    uint8_t interruptEnable, lineControl, modemControl, fifoControl, divisorLow, divisorHigh;
    char sent[FAKE_UART_SENT_MAX]; // bytes sent on the line, not in loopback
    size_t sentCount;
    size_t overruns;        // bytes written while the transmitter was busy: lost on a real chip
    size_t lineStatusReads; // how often the driver polled
    int busyLeft;
    int loopbackByte; // the byte waiting in loopback, or -1
    // Bytes received from the line, each with the line status error bits it came with (break, framing, parity,
    // overrun); read in order through the data register.
    uint8_t received[FAKE_UART_RECEIVE_MAX];
    uint8_t receivedErrors[FAKE_UART_RECEIVE_MAX];
    size_t receivedCount;
    size_t receivedNext;
};

extern struct FakeUart fakeUart;

// A present, working port at base, every register 0; the test then changes what it needs.
void fakeUartReset(uint16_t base);

// Whether the port is the UART's; its reads and writes, as tests/fake_ports.c routes them.
bool fakeUartClaims(uint16_t port);
uint8_t fakeUartRead(uint16_t port);
void fakeUartWrite(uint16_t port, uint8_t value);

// Bytes arriving on the line, after any still waiting; errors: the line status bits they come with.
void fakeUartReceive(const char *text, uint8_t errors);
