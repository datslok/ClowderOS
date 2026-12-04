// One timer for every core (time/broadcast.h) on fake hardware: what it holds, and which cores it sends to.
#include "test.h"
#include "time/broadcast.h"
#include "time/timer.h"

static constexpr unsigned CORES = 4;

struct FakeHardware {
    unsigned programs;
    unsigned stops;
    uint64_t deadlineNs;
    unsigned sent[CORES];
};

static struct FakeHardware hardware;
static struct Broadcast broadcast;
static uint64_t deadlines[CORES];

static void fakeProgram(void *context, uint64_t deadlineNs) {
    struct FakeHardware *fake = context;
    fake->programs++;
    fake->deadlineNs = deadlineNs;
}

static void fakeStop(void *context) {
    struct FakeHardware *fake = context;
    fake->stops++;
    fake->deadlineNs = TIMER_DISARMED;
}

static void fakeSend(void *context, unsigned core) {
    struct FakeHardware *fake = context;
    fake->sent[core]++;
}

static void reset(void) {
    hardware = (struct FakeHardware){.deadlineNs = TIMER_DISARMED};
    broadcastInit(
        &broadcast, deadlines, CORES,
        (struct BroadcastOps){.program = fakeProgram, .stop = fakeStop, .send = fakeSend, .context = &hardware});
}

TEST(broadcastStartsWithNothingArmed) {
    reset();
    for (unsigned core = 0; core < CORES; core++) {
        CHECK_EQUAL(deadlines[core], TIMER_DISARMED);
    }
    CHECK_EQUAL(hardware.programs, 0u);
    CHECK_EQUAL(broadcast.armedNs, TIMER_DISARMED);
}

TEST(broadcastArmsTheEarliestOfAllCores) {
    reset();
    broadcastSet(&broadcast, 2, 5000);
    CHECK_EQUAL(hardware.deadlineNs, 5000);
    broadcastSet(&broadcast, 1, 3000);
    CHECK_EQUAL(hardware.deadlineNs, 3000);
    broadcastSet(&broadcast, 3, 4000);
    CHECK_EQUAL(hardware.deadlineNs, 3000);
    CHECK_EQUAL(hardware.programs, 2u);
}

// Linux's way: a later or emptied deadline leaves the hardware, whose interrupt finds nothing due and moves on.
TEST(broadcastLeavesTheHardwareForALaterDeadline) {
    reset();
    broadcastSet(&broadcast, 0, 1000);
    broadcastSet(&broadcast, 0, 9000);
    broadcastSet(&broadcast, 0, TIMER_DISARMED);
    CHECK_EQUAL(hardware.programs, 1u);
    CHECK_EQUAL(hardware.stops, 0u);
    CHECK_EQUAL(deadlines[0], TIMER_DISARMED);
}

TEST(broadcastRunsItsOwnCoreAndSendsToTheOthersDue) {
    reset();
    broadcastSet(&broadcast, 0, 1000);
    broadcastSet(&broadcast, 1, 1000);
    broadcastSet(&broadcast, 2, 1500);
    broadcastSet(&broadcast, 3, 8000);
    CHECK(broadcastExpire(&broadcast, 0, 2000));
    CHECK_EQUAL(hardware.sent[0], 0u);
    CHECK_EQUAL(hardware.sent[1], 1u);
    CHECK_EQUAL(hardware.sent[2], 1u);
    CHECK_EQUAL(hardware.sent[3], 0u);
    CHECK_EQUAL(deadlines[0], TIMER_DISARMED);
    CHECK_EQUAL(deadlines[1], TIMER_DISARMED);
    CHECK_EQUAL(deadlines[2], TIMER_DISARMED);
    CHECK_EQUAL(deadlines[3], 8000);
    CHECK_EQUAL(hardware.deadlineNs, 8000);
}

TEST(broadcastTellsTheInterruptsCoreWhenItIsNotDue) {
    reset();
    broadcastSet(&broadcast, 1, 1000);
    broadcastSet(&broadcast, 0, 7000);
    CHECK(!broadcastExpire(&broadcast, 0, 1000));
    CHECK_EQUAL(hardware.sent[1], 1u);
    CHECK_EQUAL(deadlines[0], 7000);
}

TEST(broadcastStopsTheHardwareWhenNothingIsLeft) {
    reset();
    broadcastSet(&broadcast, 3, 1000);
    CHECK(!broadcastExpire(&broadcast, 0, 1000));
    CHECK_EQUAL(hardware.stops, 1u);
    CHECK_EQUAL(broadcast.armedNs, TIMER_DISARMED);
}

// QEMU's PIT may fire once more after it is stopped (Linux's clockevent_i8253_disable): stopping it again would load
// its counter anew and fire again, for ever.
TEST(broadcastAStrayInterruptWithNothingArmedStopsNothing) {
    reset();
    broadcastSet(&broadcast, 3, 1000);
    broadcastExpire(&broadcast, 0, 1000);
    CHECK(!broadcastExpire(&broadcast, 0, 2000));
    CHECK_EQUAL(hardware.stops, 1u);
}

// An early interrupt (a later deadline left the hardware, or a stray) wakes no one and arms the earliest left.
TEST(broadcastAnEarlyInterruptOnlyArmsTheEarliest) {
    reset();
    broadcastSet(&broadcast, 1, 1000);
    broadcastSet(&broadcast, 1, 6000);
    CHECK(!broadcastExpire(&broadcast, 0, 1000));
    CHECK_EQUAL(hardware.sent[1], 0u);
    CHECK_EQUAL(hardware.deadlineNs, 6000);
    CHECK_EQUAL(broadcast.armedNs, 6000);
}

// After the interrupt the hardware holds a later deadline, so a core coming back with an earlier one re-arms it.
TEST(broadcastACoreSentToCanArmAgain) {
    reset();
    broadcastSet(&broadcast, 1, 1000);
    broadcastSet(&broadcast, 2, 9000);
    broadcastExpire(&broadcast, 0, 1000);
    broadcastSet(&broadcast, 1, 2000);
    CHECK_EQUAL(hardware.deadlineNs, 2000);
}
