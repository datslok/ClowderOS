// The 8254 PIT's ports 0x40 (channel 0) and 0x43 (mode), as time/pit.c writes them: each write kept in order.
#pragma once

#include <stddef.h>
#include <stdint.h>

static constexpr size_t FAKE_PIT_WRITES_MAX = 16;

struct FakePitWrite {
    uint16_t port;
    uint8_t value;
};

struct FakePit {
    struct FakePitWrite writes[FAKE_PIT_WRITES_MAX];
    size_t writeCount;
};

extern struct FakePit fakePit;

void fakePitReset(void);
