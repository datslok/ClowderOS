// A fake pair of 8259 PICs for the tests, behind the fake port reads and writes (tests/fake_ports.c): each chip's
// initialization words (ICW1-4) as the datasheet sequences them, its mask, and the delays written to port 0x80.
#pragma once

#include <stdint.h>

struct FakePicChip {
    // The initialization word the next data write is: 0 none (a mask write), 2-4.
    int expecting;
    bool needsIcw4;
    uint8_t vectorBase;
    uint8_t cascade;
    uint8_t icw4;
    uint8_t mask;
    unsigned initializations;
};

struct FakePic {
    bool present;
    struct FakePicChip master;
    struct FakePicChip slave;
    // Writes to port 0x80, Linux's io_delay.
    unsigned delays;
};

extern struct FakePic fakePic;

// Two chips present, each unmasked and never initialized, as firmware might leave them; or none.
void fakePicReset(bool present);

bool fakePicClaims(uint16_t port);
uint8_t fakePicRead(uint16_t port);
void fakePicWrite(uint16_t port, uint8_t value);
