// The test build's port reads and writes (tests/fake/arch/io.h), routed to the fake device claiming the port. Reads of
// a port no device answers give 0xFF, as on a PC's bus; writes to one are lost.
#include "arch/io.h"
#include "fake_pic.h"
#include "fake_pit.h"
#include "fake_system_port.h"
#include "fake_uart.h"
#include "time/pit.h"

static constexpr uint8_t NOTHING_ANSWERS = 0xFF;

struct FakeSystemPort fakeSystemPort;
struct FakePit fakePit;

void fakePitReset(void) {
    fakePit = (struct FakePit){};
}

void fakeSystemPortReset(void) {
    fakeSystemPort = (struct FakeSystemPort){};
}

uint8_t portReadByte(uint16_t port) {
    if (fakeUartClaims(port)) {
        return fakeUartRead(port);
    }
    if (fakePicClaims(port)) {
        return fakePicRead(port);
    }
    if (port == FAKE_SYSTEM_PORT) {
        return fakeSystemPort.value;
    }
    return NOTHING_ANSWERS;
}

// No fake device has 32-bit ports: all ones, as a PC's bus answers.
uint32_t portReadLong(uint16_t port) {
    (void)port;
    return 0xFFFFFFFF;
}

void portWriteByte(uint16_t port, uint8_t value) {
    if (fakeUartClaims(port)) {
        fakeUartWrite(port, value);
    } else if (fakePicClaims(port)) {
        fakePicWrite(port, value);
    } else if (port == FAKE_SYSTEM_PORT && fakeSystemPort.writeCount < FAKE_SYSTEM_PORT_WRITES_MAX) {
        fakeSystemPort.writes[fakeSystemPort.writeCount++] = value;
    } else if ((port == PIT_CH0 || port == PIT_MODE) && fakePit.writeCount < FAKE_PIT_WRITES_MAX) {
        fakePit.writes[fakePit.writeCount++] = (struct FakePitWrite){.port = port, .value = value};
    }
}
