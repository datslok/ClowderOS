#include "fake_pic.h"

static constexpr uint16_t MASTER_COMMAND = 0x20;
static constexpr uint16_t MASTER_DATA = 0x21;
static constexpr uint16_t SLAVE_COMMAND = 0xa0;
static constexpr uint16_t SLAVE_DATA = 0xa1;
static constexpr uint16_t DELAY = 0x80;
// ICW1: bit 4 says initialization starts, bit 0 that an ICW4 follows.
static constexpr uint8_t ICW1 = 0x10;
static constexpr uint8_t ICW1_NEEDS_ICW4 = 0x01;

struct FakePic fakePic;

void fakePicReset(bool present) {
    fakePic = (struct FakePic){.present = present};
}

bool fakePicClaims(uint16_t port) {
    bool chip = port == MASTER_COMMAND || port == MASTER_DATA || port == SLAVE_COMMAND || port == SLAVE_DATA;
    return port == DELAY || (fakePic.present && chip);
}

static struct FakePicChip *chipAt(uint16_t port) {
    return port == MASTER_COMMAND || port == MASTER_DATA ? &fakePic.master : &fakePic.slave;
}

uint8_t fakePicRead(uint16_t port) {
    if (port == MASTER_DATA || port == SLAVE_DATA) {
        return chipAt(port)->mask;
    }
    return 0;
}

static void writeData(struct FakePicChip *chip, uint8_t value) {
    switch (chip->expecting) {
    case 2:
        chip->vectorBase = value;
        chip->expecting = 3;
        break;
    case 3:
        chip->cascade = value;
        chip->expecting = chip->needsIcw4 ? 4 : 0;
        chip->initializations += chip->needsIcw4 ? 0 : 1;
        break;
    case 4:
        chip->icw4 = value;
        chip->expecting = 0;
        chip->initializations++;
        break;
    default:
        chip->mask = value;
        break;
    }
}

// The datasheet: an ICW1 clears the mask, then the next data writes are ICW2-4.
void fakePicWrite(uint16_t port, uint8_t value) {
    if (port == DELAY) {
        fakePic.delays++;
        return;
    }
    struct FakePicChip *chip = chipAt(port);
    if (port == MASTER_COMMAND || port == SLAVE_COMMAND) {
        if ((value & ICW1) != 0) {
            chip->expecting = 2;
            chip->needsIcw4 = (value & ICW1_NEEDS_ICW4) != 0;
            chip->mask = 0;
        }
        return;
    }
    writeData(chip, value);
}
