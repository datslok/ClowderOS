// Port 0x61, the PC's system control port B, as the NMI's reason sees it: what a read gives, and each write taken.
#pragma once

#include <stddef.h>
#include <stdint.h>

static constexpr uint16_t FAKE_SYSTEM_PORT = 0x61;
static constexpr size_t FAKE_SYSTEM_PORT_WRITES_MAX = 8;

struct FakeSystemPort {
    uint8_t value;
    uint8_t writes[FAKE_SYSTEM_PORT_WRITES_MAX];
    size_t writeCount;
};

extern struct FakeSystemPort fakeSystemPort;

// Reads give 0, nothing written.
void fakeSystemPortReset(void);
