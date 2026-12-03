// The TSC's rate (time/tsc.h): CPUID's exact sources first, else measured against a simulated PM timer, with Linux's
// rules against stalls (arch/x86/kernel/tsc.c, tsc_read_refs and pit_hpet_ptimer_calibrate_cpu).
#include "test.h"
#include "time/tsc.h"

static constexpr uint64_t MHZ = 1'000'000;

// An exact rate from the hypervisor's leaf wins over the crystal's.
TEST(theHypervisorsRateComesFirst) {
    struct TscCpuid cpuid = {
        .hypervisorKhz = 2'400'000, .ratioDenominator = 2, .ratioNumerator = 100, .crystalHz = 38'400'000};
    struct TscRate rate = tscExactRate(&cpuid);
    CHECK_EQUAL(rate.hz, 2400 * MHZ);
    CHECK_EQUAL(rate.source, TSC_RATE_HYPERVISOR);
}

// CPUID 0x15: TSC = crystal × EBX / EAX, here 38.4 MHz × 125 / 2.
TEST(theCrystalTimesTheRatioIsExact) {
    struct TscCpuid cpuid = {.ratioDenominator = 2, .ratioNumerator = 125, .crystalHz = 38'400'000};
    struct TscRate rate = tscExactRate(&cpuid);
    CHECK_EQUAL(rate.hz, 2400 * MHZ);
    CHECK_EQUAL(rate.source, TSC_RATE_CRYSTAL);
}

// Kaby Lake's values from an InstLatx64 dump (docs/research/TIME.md): the ratio without the crystal is no rate.
TEST(aRatioWithoutTheCrystalIsNotExact) {
    struct TscCpuid cpuid = {.ratioDenominator = 2, .ratioNumerator = 226, .baseMhz = 2700};
    CHECK_EQUAL(tscExactRate(&cpuid).source, TSC_RATE_NONE);
    struct TscCpuid noDenominator = {.ratioNumerator = 226, .crystalHz = 24 * MHZ};
    CHECK_EQUAL(tscExactRate(&noDenominator).source, TSC_RATE_NONE);
}

TEST(theBaseClockIsTheLastResort) {
    struct TscCpuid cpuid = {.baseMhz = 2700};
    struct TscRate rate = tscBaseClockRate(&cpuid);
    CHECK_EQUAL(rate.hz, 2700 * MHZ);
    CHECK_EQUAL(rate.source, TSC_RATE_BASE_CLOCK);
    struct TscCpuid none = {};
    CHECK_EQUAL(tscBaseClockRate(&none).source, TSC_RATE_NONE);
}

// A simulated machine: a TSC at hz, each read costing cycles, and a reference (the PM timer unless referenceHz says
// otherwise) counting the same time from start. An SMI may land after the reference's read numbered stallAt (or every
// read), before the TSC is read again.
struct FakeMachine {
    uint64_t hz;
    uint64_t tsc;
    uint64_t start;
    uint64_t mask;
    uint64_t referenceHz;
    unsigned reads;
    unsigned stallAt;
    uint64_t stallCycles;
    bool stallEvery;
    bool stuck;
};

static constexpr uint64_t TSC_READ_CYCLES = 30;
static constexpr uint64_t PM_READ_CYCLES = 1000;
static constexpr uint64_t SMI_CYCLES = 1'000'000;
static constexpr unsigned NO_STALL = ~0u;

static uint64_t fakeReadTsc(void *context) {
    struct FakeMachine *machine = context;
    machine->tsc += TSC_READ_CYCLES;
    return machine->tsc;
}

static uint64_t referenceHz(const struct FakeMachine *machine) {
    return machine->referenceHz != 0 ? machine->referenceHz : PM_TIMER_HZ;
}

static uint64_t fakeReadReference(void *context) {
    struct FakeMachine *machine = context;
    machine->tsc += PM_READ_CYCLES;
    uint64_t ticks = (uint64_t)((unsigned __int128)machine->tsc * referenceHz(machine) / machine->hz);
    uint64_t value = machine->stuck ? machine->mask : (machine->start + ticks) & machine->mask;
    if (machine->stallEvery || machine->reads == machine->stallAt) {
        machine->tsc += machine->stallCycles != 0 ? machine->stallCycles : SMI_CYCLES;
    }
    machine->reads++;
    return value;
}

static uint64_t calibrateWindows(struct FakeMachine *machine, unsigned windows) {
    const struct ClockCounter reference = {.name = "fake",
                                           .read = fakeReadReference,
                                           .context = machine,
                                           .mask = machine->mask,
                                           .hz = referenceHz(machine)};
    const struct TscCalibration calibration = {
        .readTsc = fakeReadTsc,
        .context = machine,
        .reference = &reference,
        .windowTicks = referenceHz(machine) / 100,
        .windows = windows,
    };
    return tscCalibrate(&calibration);
}

// Linux's boot windows: three of 10 ms.
static uint64_t calibrate(struct FakeMachine *machine) {
    return calibrateWindows(machine, 3);
}

// Within 200 ppm: a PM tick (279 ns) and a read's cost over 10 ms are ~70 ppm.
static bool near(uint64_t measured, uint64_t hz) {
    uint64_t error = measured > hz ? measured - hz : hz - measured;
    return error <= hz / 5000;
}

TEST(theRateIsMeasuredAgainstThePmTimer) {
    struct FakeMachine machine = {.hz = 2400 * MHZ, .mask = PM_TIMER_MASK_24, .stallAt = NO_STALL};
    CHECK(near(calibrate(&machine), 2400 * MHZ));
}

// The 24-bit timer wraps every 4.69 s; started just below the wrap, every window crosses it.
TEST(aWrapOfTheTwentyFourBitTimerIsCounted) {
    struct FakeMachine machine = {
        .hz = 3 * 1000 * MHZ, .start = 0xffff00, .mask = PM_TIMER_MASK_24, .stallAt = NO_STALL};
    CHECK(near(calibrate(&machine), 3 * 1000 * MHZ));
}

TEST(aWrapOfTheThirtyTwoBitTimerIsCounted) {
    struct FakeMachine machine = {.hz = 1800 * MHZ, .start = 0xffffff00, .mask = 0xffffffff, .stallAt = NO_STALL};
    CHECK(near(calibrate(&machine), 1800 * MHZ));
}

// Linux's first reference: QEMU's HPET, 64 bits at 100 MHz, which a 10 ms window measures to a tick in a million.
TEST(theRateIsMeasuredAgainstTheHpet) {
    struct FakeMachine machine = {
        .hz = 2400 * MHZ, .mask = UINT64_MAX, .referenceHz = 100 * MHZ, .start = 1ull << 40, .stallAt = NO_STALL};
    CHECK(near(calibrate(&machine), 2400 * MHZ));
}

// A 32-bit HPET at 14.318 MHz, started just below its wrap.
TEST(aWrapOfAThirtyTwoBitHpetIsCounted) {
    struct FakeMachine machine = {
        .hz = 2400 * MHZ, .mask = 0xffffffff, .referenceHz = 14'318'179, .start = 0xffffff00, .stallAt = NO_STALL};
    CHECK(near(calibrate(&machine), 2400 * MHZ));
}

// An SMI between the PM timer's read and the TSC's makes the reference late by a millisecond: thrown away and read
// again, it costs nothing. Kept, the first window would measure 4% slow, and the lowest window is the one kept.
TEST(aStalledReferenceIsReadAgain) {
    struct FakeMachine machine = {.hz = 2400 * MHZ, .mask = PM_TIMER_MASK_24, .stallAt = 0};
    CHECK(near(calibrate(&machine), 2400 * MHZ));
}

// Linux's tsc_read_refs limit: a 32nd of a millisecond of the TSC (tsc_khz >> 5), or 0x20000 cycles before its rate is
// known.
TEST(theReferenceBracketIsLinuxs) {
    CHECK_EQUAL(tscReferenceMostCycles(0), 0x20000u);
    CHECK_EQUAL(tscReferenceMostCycles(2400 * MHZ), 75'000u);
    CHECK_EQUAL(tscReferenceMostCycles(4200 * MHZ), 131'250u);
}

static bool readReference(struct FakeMachine *machine, uint64_t knownHz) {
    const struct ClockCounter reference = {
        .name = "fake", .read = fakeReadReference, .context = machine, .mask = machine->mask, .hz = PM_TIMER_HZ};
    const struct TscCalibration calibration = {
        .readTsc = fakeReadTsc, .context = machine, .reference = &reference, .tscHz = knownHz};
    struct TscReference read;
    return tscReadReference(&calibration, &read);
}

// A 100,000-cycle stall is past a 2.4 GHz TSC's 75,000 and read again, within a 4.2 GHz TSC's 131,250 and kept, and
// within 0x20000 while the rate is unknown.
TEST(theBracketGrowsWithTheKnownRate) {
    struct FakeMachine slow = {.hz = 2400 * MHZ, .mask = PM_TIMER_MASK_24, .stallAt = 0, .stallCycles = 100'000};
    CHECK(readReference(&slow, 2400 * MHZ));
    CHECK_EQUAL(slow.reads, 2u);
    struct FakeMachine fast = {.hz = 4200 * MHZ, .mask = PM_TIMER_MASK_24, .stallAt = 0, .stallCycles = 100'000};
    CHECK(readReference(&fast, 4200 * MHZ));
    CHECK_EQUAL(fast.reads, 1u);
    struct FakeMachine unknown = {.hz = 2400 * MHZ, .mask = PM_TIMER_MASK_24, .stallAt = 0, .stallCycles = 100'000};
    CHECK(readReference(&unknown, 0));
    CHECK_EQUAL(unknown.reads, 1u);
}

// A stall too short for the bracket to see (40,000 cycles) in the first window's last reference makes that window
// 0.17% fast; the others are right, and the lowest is kept.
TEST(theLowestWindowIsKept) {
    struct FakeMachine clean = {.hz = 2400 * MHZ, .mask = PM_TIMER_MASK_24, .stallAt = NO_STALL};
    calibrateWindows(&clean, 1);
    struct FakeMachine machine = {
        .hz = 2400 * MHZ, .mask = PM_TIMER_MASK_24, .stallAt = clean.reads - 1, .stallCycles = 40'000};
    CHECK(near(calibrate(&machine), 2400 * MHZ));
}

TEST(everyReferenceStalledGivesNoRate) {
    struct FakeMachine machine = {.hz = 2400 * MHZ, .mask = PM_TIMER_MASK_24, .stallEvery = true};
    CHECK_EQUAL(calibrate(&machine), 0);
}

// No PM timer at the port (reads all ones): the wait gives up after the window at 10 GHz, so the boot goes on.
TEST(aStuckPmTimerGivesNoRate) {
    struct FakeMachine machine = {.hz = 2400 * MHZ, .mask = PM_TIMER_MASK_24, .stallAt = NO_STALL, .stuck = true};
    CHECK_EQUAL(calibrate(&machine), 0);
}

// A stuck HPET gives up after its own windows at 10 GHz, 10^8 cycles each, not the PM timer's 28 times as many.
TEST(aStuckHpetGivesUpAfterItsWindows) {
    struct FakeMachine machine = {
        .hz = 2400 * MHZ, .mask = UINT64_MAX, .referenceHz = 100 * MHZ, .stallAt = NO_STALL, .stuck = true};
    CHECK_EQUAL(calibrate(&machine), 0);
    CHECK(machine.tsc < 3 * (TSC_MAX_HZ / 100 + 1'000'000));
}

// The refinement's second (time/tsc.h): 3,579,545 ticks over exactly 2.4 × 10^9 cycles is 2.4 GHz, across the 24-bit
// timer's wrap.
static const struct ClockCounter PM_TIMER_24 = {.name = "acpi_pm", .mask = PM_TIMER_MASK_24, .hz = PM_TIMER_HZ};

TEST(theRateBetweenTwoReferencesCrossesTheWrap) {
    struct TscReference start = {.ticks = 0xfff000, .tsc = 1000};
    struct TscReference end = {.ticks = (0xfff000 + PM_TIMER_HZ) & PM_TIMER_MASK_24, .tsc = 1000 + 2400 * MHZ};
    CHECK_EQUAL(tscRateBetween(&start, &end, &PM_TIMER_24), 2400 * MHZ);
}

// The HPET's second: 100,000,000 ticks over 2.4 × 10^9 cycles, its rate taken from the counter.
TEST(theRateBetweenTwoReferencesTakesTheCountersRate) {
    const struct ClockCounter hpet = {.name = "hpet", .mask = UINT64_MAX, .hz = 100 * MHZ};
    struct TscReference start = {.ticks = 5, .tsc = 1000};
    struct TscReference end = {.ticks = 5 + 100 * MHZ, .tsc = 1000 + 2400 * MHZ};
    CHECK_EQUAL(tscRateBetween(&start, &end, &hpet), 2400 * MHZ);
}

// Linux's "hpet or pmtimer available ?": a PM timer that did not move gives no rate, not a division by zero.
TEST(aStillPmTimerGivesNoRateBetween) {
    struct TscReference start = {.ticks = 5, .tsc = 1000};
    struct TscReference end = {.ticks = 5, .tsc = 2000};
    CHECK_EQUAL(tscRateBetween(&start, &end, &PM_TIMER_24), 0);
}

// Within 1 part in 100 of the boot's rate, either way, the refined rate is taken; further, or none at all, it is not.
TEST(aRefinedRateIsTakenWithinOnePercent) {
    CHECK(tscRefinementAccepted(2400 * MHZ, 2400 * MHZ + 24 * MHZ));
    CHECK(tscRefinementAccepted(2400 * MHZ, 2400 * MHZ - 24 * MHZ));
    CHECK(!tscRefinementAccepted(2400 * MHZ, 2400 * MHZ + 24 * MHZ + 1));
    CHECK(!tscRefinementAccepted(2400 * MHZ, 2400 * MHZ - 24 * MHZ - 1));
    CHECK(!tscRefinementAccepted(2400 * MHZ, 0));
}
