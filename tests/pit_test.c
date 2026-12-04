// The PIT's channel 0 as the shared timer (time/pit.h), its writes read back from the fake ports.
#include "fake_pit.h"
#include "test.h"
#include "time/pit.h"

static void checkWrite(size_t index, uint16_t port, uint8_t value) {
    CHECK(index < fakePit.writeCount);
    CHECK_EQUAL(fakePit.writes[index].port, port);
    CHECK_EQUAL(fakePit.writes[index].value, value);
}

// 1,193,182 Hz: 1 ms is 1193.182 ticks, rounded up so the interrupt never comes early.
TEST(pitCountsRoundUpAndClampToLinuxsLimits) {
    CHECK_EQUAL(pitCountFor(1'000'000), 1194u);
    CHECK_EQUAL(pitCountFor(0), PIT_MIN_DELTA);
    CHECK_EQUAL(pitCountFor(12'000), PIT_MIN_DELTA);
    CHECK_EQUAL(pitCountFor(27'000'000), 32'216u);
    CHECK_EQUAL(pitCountFor(28'000'000), PIT_MAX_DELTA);
    CHECK_EQUAL(pitCountFor(UINT64_MAX), PIT_MAX_DELTA);
}

// Linux's pit_set_oneshot (0x38) once, then pit_next_event's low byte and high byte each time.
TEST(pitArmSetsOneShotModeOnceThenTheCount) {
    fakePitReset();
    struct PitEvent pit = {};
    pitEventArm(&pit, 1'000'000);
    pitEventArm(&pit, 27'000'000);
    CHECK_EQUAL(fakePit.writeCount, 5u);
    checkWrite(0, PIT_MODE, 0x38);
    checkWrite(1, PIT_CH0, 1194 & 0xff);
    checkWrite(2, PIT_CH0, 1194 >> 8);
    checkWrite(3, PIT_CH0, 32'216 & 0xff);
    checkWrite(4, PIT_CH0, 32'216 >> 8);
}

// Linux's clockevent_i8253_disable, then the mode set again by the next arming.
TEST(pitStopIsLinuxsFourWritesAndTheNextArmSetsTheModeAgain) {
    fakePitReset();
    struct PitEvent pit = {};
    pitEventArm(&pit, 1'000'000);
    pitEventStop(&pit);
    CHECK_EQUAL(fakePit.writeCount, 7u);
    checkWrite(3, PIT_MODE, 0x30);
    checkWrite(4, PIT_CH0, 0);
    checkWrite(5, PIT_CH0, 0);
    checkWrite(6, PIT_MODE, 0x30);
    pitEventArm(&pit, 1'000'000);
    checkWrite(7, PIT_MODE, 0x38);
}
