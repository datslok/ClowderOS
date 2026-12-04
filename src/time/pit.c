#include "time/pit.h"

#include "arch/io.h"
#include "lib/time_units.h"

uint16_t pitCountFor(uint64_t ns) {
    unsigned __int128 count = ((unsigned __int128)ns * PIT_TICK_RATE + NS_PER_SECOND - 1) / NS_PER_SECOND;
    return count < PIT_MIN_DELTA ? PIT_MIN_DELTA : count > PIT_MAX_DELTA ? PIT_MAX_DELTA : (uint16_t)count;
}

void pitEventArm(struct PitEvent *pit, uint64_t ns) {
    if (!pit->oneShot) {
        portWriteByte(PIT_MODE, PIT_MODE_ONE_SHOT);
        pit->oneShot = true;
    }
    uint16_t count = pitCountFor(ns);
    portWriteByte(PIT_CH0, (uint8_t)count);
    portWriteByte(PIT_CH0, (uint8_t)(count >> 8));
}

void pitEventStop(struct PitEvent *pit) {
    portWriteByte(PIT_MODE, PIT_MODE_STOP);
    portWriteByte(PIT_CH0, 0);
    portWriteByte(PIT_CH0, 0);
    portWriteByte(PIT_MODE, PIT_MODE_STOP);
    pit->oneShot = false;
}
