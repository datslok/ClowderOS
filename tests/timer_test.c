// A core's timer events (time/timer.h) on a fake device, and the choice of hardware and the APIC timer's arithmetic
// (time/timer_device.h) on simulated CPUs.
#include "test.h"
#include "time/timer.h"
#include "time/timer_device.h"

// A fake one-shot: every program and stop counted, the deadline it holds.
struct FakeDevice {
    unsigned programs;
    unsigned stops;
    uint64_t deadlineNs;
};

static void fakeProgram(void *context, uint64_t deadlineNs) {
    struct FakeDevice *device = context;
    device->programs++;
    device->deadlineNs = deadlineNs;
}

static void fakeStop(void *context) {
    struct FakeDevice *device = context;
    device->stops++;
    device->deadlineNs = TIMER_DISARMED;
}

static struct FakeDevice device;
static struct TimerQueue queue;

// What ran, in order: each event's tag.
static constexpr size_t RAN_MOST = 16;
static int ran[RAN_MOST];
static size_t ranCount;

struct TaggedEvent {
    struct TimerEvent event;
    int tag;
};

static void record(struct TimerEvent *event, uint64_t) {
    if (ranCount < RAN_MOST) {
        ran[ranCount++] = RB_ENTRY(event, struct TaggedEvent, event)->tag;
    }
}

static void reset(void) {
    device = (struct FakeDevice){.deadlineNs = TIMER_DISARMED};
    timerQueueInit(&queue, (struct TimerDevice){.program = fakeProgram, .stop = fakeStop, .context = &device});
    ranCount = 0;
}

static struct TaggedEvent tagged(int tag) {
    return (struct TaggedEvent){.event = {.expire = record}, .tag = tag};
}

TEST(theDeviceHoldsTheEarliestDeadline) {
    reset();
    struct TaggedEvent late = tagged(1);
    struct TaggedEvent early = tagged(2);
    timerQueueAdd(&queue, &late.event, 5000);
    CHECK_EQUAL(device.deadlineNs, 5000);
    timerQueueAdd(&queue, &early.event, 2000);
    CHECK_EQUAL(device.deadlineNs, 2000);
    CHECK_EQUAL(device.programs, 2u);
}

// A later event leaves the hardware alone: Gleixner's series cut hackbench's ~2500 timer writes a second to ~100 so.
TEST(aLaterEventWritesNothing) {
    reset();
    struct TaggedEvent first = tagged(1);
    struct TaggedEvent second = tagged(2);
    timerQueueAdd(&queue, &first.event, 1000);
    timerQueueAdd(&queue, &second.event, 3000);
    timerQueueRemove(&queue, &second.event);
    CHECK_EQUAL(device.programs, 1u);
    CHECK_EQUAL(device.stops, 0u);
}

TEST(theInterruptRunsWhatIsDueInOrderAndSetsTheNext) {
    reset();
    struct TaggedEvent events[] = {tagged(1), tagged(2), tagged(3), tagged(4)};
    timerQueueAdd(&queue, &events[2].event, 3000);
    timerQueueAdd(&queue, &events[0].event, 1000);
    timerQueueAdd(&queue, &events[3].event, 9000);
    timerQueueAdd(&queue, &events[1].event, 2000);
    timerQueueExpire(&queue, 3000);
    REQUIRE_EQUAL(ranCount, 3u);
    CHECK_EQUAL(ran[0], 1);
    CHECK_EQUAL(ran[1], 2);
    CHECK_EQUAL(ran[2], 3);
    CHECK(!events[0].event.queued);
    CHECK(events[3].event.queued);
    CHECK_EQUAL(device.deadlineNs, 9000);
}

// Events due together run in the order they were queued.
TEST(equalDeadlinesRunInTheirOrder) {
    reset();
    struct TaggedEvent events[] = {tagged(1), tagged(2), tagged(3)};
    for (size_t i = 0; i < 3; i++) {
        timerQueueAdd(&queue, &events[i].event, 4000);
    }
    timerQueueExpire(&queue, 4000);
    REQUIRE_EQUAL(ranCount, 3u);
    CHECK_EQUAL(ran[0], 1);
    CHECK_EQUAL(ran[1], 2);
    CHECK_EQUAL(ran[2], 3);
}

// A clamped APIC wait runs out before the deadline: nothing runs, the device is set again for the same deadline.
TEST(anEarlyInterruptSetsTheDeviceAgain) {
    reset();
    struct TaggedEvent event = tagged(1);
    timerQueueAdd(&queue, &event.event, 5'000'000'000);
    timerQueueExpire(&queue, 2'000'000'000);
    CHECK_EQUAL(ranCount, 0u);
    CHECK_EQUAL(device.programs, 2u);
    CHECK_EQUAL(device.deadlineNs, 5'000'000'000);
}

// The last event taken off disarms the device; after the last one ran, the one-shot is spent and nothing is written.
TEST(anEmptyQueueLeavesTheDeviceDisarmed) {
    reset();
    struct TaggedEvent event = tagged(1);
    timerQueueAdd(&queue, &event.event, 1000);
    timerQueueRemove(&queue, &event.event);
    CHECK_EQUAL(device.stops, 1u);
    CHECK_EQUAL(device.deadlineNs, TIMER_DISARMED);
    timerQueueAdd(&queue, &event.event, 1000);
    timerQueueExpire(&queue, 1000);
    CHECK_EQUAL(device.stops, 1u);
    CHECK_EQUAL(device.programs, 2u);
    timerQueueRemove(&queue, &event.event);
    CHECK_EQUAL(device.stops, 1u);
}

// The first event moved later: the next one becomes the earliest.
TEST(aQueuedEventMoves) {
    reset();
    struct TaggedEvent first = tagged(1);
    struct TaggedEvent second = tagged(2);
    timerQueueAdd(&queue, &first.event, 1000);
    timerQueueAdd(&queue, &second.event, 2000);
    timerQueueAdd(&queue, &first.event, 3000);
    CHECK_EQUAL(device.deadlineNs, 2000);
    timerQueueExpire(&queue, 3000);
    REQUIRE_EQUAL(ranCount, 2u);
    CHECK_EQUAL(ran[0], 2);
    CHECK_EQUAL(ran[1], 1);
}

// An event queuing itself again from its own expiry, as a periodic one would: run once, then set for its next time.
static void again(struct TimerEvent *event, uint64_t nowNs) {
    record(event, nowNs);
    timerQueueAdd(&queue, event, nowNs + 1000);
}

TEST(anEventMayQueueItselfAgain) {
    reset();
    struct TaggedEvent event = {.event = {.expire = again}, .tag = 7};
    timerQueueAdd(&queue, &event.event, 1000);
    timerQueueExpire(&queue, 1500);
    CHECK_EQUAL(ranCount, 1u);
    CHECK(event.event.queued);
    CHECK_EQUAL(device.deadlineNs, 2500);
}

// Many events in random order come out sorted: the tree and its earliest node agree.
TEST(manyEventsRunSorted) {
    reset();
    static struct TaggedEvent events[200];
    uint32_t state = 12345;
    for (size_t i = 0; i < 200; i++) {
        state = state * 1103515245 + 12345;
        events[i] = tagged((int)i);
        timerQueueAdd(&queue, &events[i].event, state >> 8);
    }
    uint64_t last = 0;
    while (queue.first != nullptr) {
        uint64_t deadline = queue.first->deadlineNs;
        CHECK(deadline >= last);
        CHECK_EQUAL(device.deadlineNs, deadline);
        last = deadline;
        timerQueueExpire(&queue, deadline);
    }
    CHECK_EQUAL(queue.programmedNs, TIMER_DISARMED);
}

// A Kaby Lake laptop CPU: Kaby Lake-L, family 6 model 0x8e; Linux wants microcode 0x52.
static constexpr struct TimerFacts KABY_LAKE = {
    .tscDeadline = true, .intel = true, .family = 6, .model = 0x8e, .stepping = 9, .microcode = 0xf6};

TEST(theTscDeadlineIsChosenWhenFine) {
    struct TimerChoice choice = timerChoose(&KABY_LAKE);
    CHECK(choice.tscDeadline);
    CHECK_EQUAL(choice.microcodeNeeded, 0u);
}

TEST(withoutTheBitTheApicTimerIsChosen) {
    struct TimerFacts zen4 = {.family = 0x19, .model = 0x61};
    struct TimerChoice choice = timerChoose(&zen4);
    CHECK(!choice.tscDeadline);
    CHECK_EQUAL(choice.microcodeNeeded, 0u);
}

TEST(oldMicrocodeRefusesTheTscDeadline) {
    struct TimerFacts facts = KABY_LAKE;
    facts.microcode = 0x51;
    struct TimerChoice choice = timerChoose(&facts);
    CHECK(!choice.tscDeadline);
    CHECK_EQUAL(choice.microcodeNeeded, 0x52u);
    facts.microcode = 0x52;
    CHECK(timerChoose(&facts).tscDeadline);
}

// Linux's steppings: Haswell-X's EP (stepping 2) needs 0x3a, a stepping the table does not name needs nothing;
// Skylake-X from stepping 5 matches with revision 0, so any microcode passes.
TEST(theErrataMatchTheirSteppings) {
    struct TimerFacts haswellX = {.tscDeadline = true, .intel = true, .family = 6, .model = 0x3f, .stepping = 2};
    CHECK_EQUAL(timerChoose(&haswellX).microcodeNeeded, 0x3au);
    haswellX.stepping = 3;
    CHECK(timerChoose(&haswellX).tscDeadline);
    struct TimerFacts skylakeX = {.tscDeadline = true, .intel = true, .family = 6, .model = 0x55, .stepping = 7};
    CHECK(timerChoose(&skylakeX).tscDeadline);
}

// Under a hypervisor the microcode is the host's business, as Linux skips the check; and the table is Intel's alone.
TEST(theErrataAreSkippedWhereTheyCannotApply) {
    struct TimerFacts facts = KABY_LAKE;
    facts.microcode = 0x1;
    facts.hypervisor = true;
    CHECK(timerChoose(&facts).tscDeadline);
    struct TimerFacts other = KABY_LAKE;
    other.microcode = 0x1;
    other.intel = false;
    CHECK(timerChoose(&other).tscDeadline);
}

static constexpr uint64_t MHZ = 1'000'000;

// A 100 MHz APIC timer against a 2.4 GHz TSC: one count each 24 cycles, 1/24 shifted.
TEST(theHypervisorNamesTheApicTimersRate) {
    struct TscCpuid cpuid = {.hypervisorApicKhz = 100'000, .crystalHz = 24 * MHZ};
    struct ApicTimerRate rate = apicTimerExactRate(&cpuid, 2400 * MHZ);
    CHECK_EQUAL(rate.source, APIC_TIMER_HYPERVISOR);
    CHECK_EQUAL(rate.countsPerCycle, (100ull << 32) / 2400);
}

TEST(theCrystalIsTheApicTimersRate) {
    struct TscCpuid cpuid = {.crystalHz = 38'400'000};
    struct ApicTimerRate rate = apicTimerExactRate(&cpuid, 2400 * MHZ);
    CHECK_EQUAL(rate.source, APIC_TIMER_CRYSTAL);
    CHECK_EQUAL(rate.countsPerCycle, (38'400'000ull << 32) / (2400 * MHZ));
    struct TscCpuid none = {};
    CHECK_EQUAL(apicTimerExactRate(&none, 2400 * MHZ).source, APIC_TIMER_NONE);
}

// A timer at a quarter of the TSC's rate: 400,000 cycles are 100,000 counts; a part count rounds up, so the timer
// never fires early.
TEST(aWaitBecomesItsCount) {
    uint64_t quarter = 1ull << (APIC_TIMER_SHIFT - 2);
    CHECK_EQUAL(apicTimerCount(400'000, quarter), 100'000u);
    CHECK_EQUAL(apicTimerCount(400'001, quarter), 100'001u);
}

TEST(aCountIsClampedToLinuxsLimits) {
    uint64_t oneToOne = 1ull << APIC_TIMER_SHIFT;
    CHECK_EQUAL(apicTimerCount(0, oneToOne), APIC_TIMER_MIN_COUNT);
    CHECK_EQUAL(apicTimerCount(3, oneToOne), APIC_TIMER_MIN_COUNT);
    CHECK_EQUAL(apicTimerCount(1ull << 40, oneToOne), APIC_TIMER_MAX_COUNT);
    CHECK_EQUAL(apicTimerCount(UINT64_MAX, UINT64_MAX), APIC_TIMER_MAX_COUNT);
}

// A simulated APIC timer counting down from 2^32 - 1 at apicHz while the clock's counter (a TSC, or an HPET) runs at
// tscHz, each read costing cycles; a stall of stallCycles (a million if 0) may land after the count's read numbered
// stallAt.
struct FakeTimer {
    uint64_t tscHz;
    uint64_t apicHz;
    uint64_t tsc;
    unsigned reads;
    unsigned stallAt;
    uint64_t stallCycles;
    uint64_t bracketMost;
    bool stallEvery;
    bool stopped;
    // Another pattern of stalls, by the read's number.
    bool (*stalls)(unsigned read);
};

static uint64_t fakeReadTsc(void *context) {
    struct FakeTimer *timer = context;
    timer->tsc += 30;
    return timer->tsc;
}

static uint32_t fakeReadCount(void *context) {
    struct FakeTimer *timer = context;
    timer->tsc += 500;
    uint64_t counted = (uint64_t)((unsigned __int128)timer->tsc * timer->apicHz / timer->tscHz);
    uint32_t count = timer->stopped || counted >= UINT32_MAX ? 0 : (uint32_t)(UINT32_MAX - counted);
    if (timer->stallEvery || timer->reads == timer->stallAt ||
        (timer->stalls != nullptr && timer->stalls(timer->reads))) {
        timer->tsc += timer->stallCycles != 0 ? timer->stallCycles : 1'000'000;
    }
    timer->reads++;
    return count;
}

static struct ApicTimerMeasurement measureFully(struct FakeTimer *timer) {
    const struct ApicTimerCalibration calibration = {
        .readCycles = fakeReadTsc,
        .readCount = fakeReadCount,
        .context = timer,
        .windowCycles = timer->tscHz / 1000 * 30,
        .bracketMost = timer->bracketMost != 0 ? timer->bracketMost : tscReferenceMostCycles(timer->tscHz),
    };
    return apicTimerMeasure(&calibration);
}

static uint64_t measure(struct FakeTimer *timer) {
    return measureFully(timer).countsPerCycle;
}

// Within 1 part in 10^5 of the true ratio.
static bool closeTo(uint64_t measured, uint64_t apicHz, uint64_t tscHz) {
    uint64_t truth = (uint64_t)(((unsigned __int128)apicHz << APIC_TIMER_SHIFT) / tscHz);
    uint64_t difference = measured > truth ? measured - truth : truth - measured;
    return difference <= truth / 100'000;
}

// Against QEMU's 100 MHz HPET, the bracket 50 µs of its ticks: a 100 µs stall in the first count's reads is thrown
// away. Taken, as 50,000 ticks (500 µs) would take it, the window would read 0.3% short.
TEST(theApicTimerIsMeasuredAgainstASlowerCounterWithItsOwnBracket) {
    struct FakeTimer timer = {
        .tscHz = 100 * MHZ, .apicHz = 1000 * MHZ, .stallAt = 0, .stallCycles = 10'000, .bracketMost = 5'000};
    CHECK(closeTo(measure(&timer), 1000 * MHZ, 100 * MHZ));
}

TEST(theApicTimerIsMeasuredAgainstTheTsc) {
    struct FakeTimer timer = {.tscHz = 2400 * MHZ, .apicHz = 1000 * MHZ, .stallAt = ~0u};
    CHECK(closeTo(measure(&timer), 1000 * MHZ, 2400 * MHZ));
    struct FakeTimer zen = {.tscHz = 4200 * MHZ, .apicHz = 100 * MHZ, .stallAt = ~0u};
    CHECK(closeTo(measure(&zen), 100 * MHZ, 4200 * MHZ));
}

// A stall between the count's read and the TSC's after it is thrown away and read again.
TEST(aStalledCountIsReadAgain) {
    struct FakeTimer timer = {.tscHz = 2400 * MHZ, .apicHz = 1000 * MHZ, .stallAt = 0};
    CHECK(closeTo(measure(&timer), 1000 * MHZ, 2400 * MHZ));
}

// QEMU's software CPU: a count's read takes some 47,000 TSC cycles at 4.2 GHz, past 50,000 under a busy host. Within
// Linux's 131,250 it is kept.
TEST(qemusSlowCountReadsAreWithinTheBracket) {
    struct FakeTimer timer = {.tscHz = 4200 * MHZ, .apicHz = 1000 * MHZ, .stallEvery = true, .stallCycles = 60'000};
    CHECK(closeTo(measure(&timer), 1000 * MHZ, 4200 * MHZ));
}

// Every try at the window's start stalls in the first measurement (5 reads); the second measurement succeeds.
static bool firstStartStalls(unsigned read) {
    return read < TSC_REFERENCE_TRIES;
}

TEST(aFailedMeasurementIsTriedAgain) {
    struct FakeTimer timer = {.tscHz = 2400 * MHZ, .apicHz = 1000 * MHZ, .stallAt = ~0u, .stalls = firstStartStalls};
    struct ApicTimerMeasurement measured = measureFully(&timer);
    CHECK(closeTo(measured.countsPerCycle, 1000 * MHZ, 2400 * MHZ));
    CHECK_EQUAL(measured.failure, APIC_MEASURE_DONE);
}

// Each measurement's start read clean, every read at its end stalled: each try reads once, then 5 times.
static bool everyEndStalls(unsigned read) {
    return read % (1 + TSC_REFERENCE_TRIES) != 0;
}

// Three tries, as Linux's pit_hpet_ptimer_calibrate_cpu, then no rate and the last try's reason.
TEST(threeFailedMeasurementsGiveTheirReason) {
    struct FakeTimer stalled = {.tscHz = 2400 * MHZ, .apicHz = 1000 * MHZ, .stallEvery = true};
    struct ApicTimerMeasurement measured = measureFully(&stalled);
    CHECK_EQUAL(measured.countsPerCycle, 0);
    CHECK_EQUAL(measured.failure, APIC_MEASURE_START_STALLED);
    CHECK_EQUAL(stalled.reads, APIC_MEASURE_TRIES * TSC_REFERENCE_TRIES);
    struct FakeTimer endStalled = {.tscHz = 2400 * MHZ, .apicHz = 1000 * MHZ, .stallAt = ~0u, .stalls = everyEndStalls};
    measured = measureFully(&endStalled);
    CHECK_EQUAL(measured.countsPerCycle, 0);
    CHECK_EQUAL(measured.failure, APIC_MEASURE_END_STALLED);
    CHECK_EQUAL(endStalled.reads, APIC_MEASURE_TRIES * (1 + TSC_REFERENCE_TRIES));
}

TEST(aTimerThatNeverCountsGivesNoRate) {
    struct FakeTimer stopped = {.tscHz = 2400 * MHZ, .apicHz = 1000 * MHZ, .stallAt = ~0u, .stopped = true};
    struct ApicTimerMeasurement measured = measureFully(&stopped);
    CHECK_EQUAL(measured.countsPerCycle, 0);
    CHECK_EQUAL(measured.failure, APIC_MEASURE_NO_COUNT);
}

// A timer so fast it counts its 2^32 down within the window stops at 0: what it counted is unknown, so no rate.
TEST(aTimerThatRanOutGivesNoRate) {
    struct FakeTimer timer = {.tscHz = 2400 * MHZ, .apicHz = 200'000 * MHZ, .stallAt = ~0u};
    struct ApicTimerMeasurement measured = measureFully(&timer);
    CHECK_EQUAL(measured.countsPerCycle, 0);
    CHECK_EQUAL(measured.failure, APIC_MEASURE_NO_COUNT);
}
