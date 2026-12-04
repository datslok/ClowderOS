#include "lib/errno.h"
#include "log/log.h"
#include "log_helpers.h"
#include "test.h"
#include "time/hpet.h"

#include <string.h>

// A fake HPET: its registers as 32-bit words; the counter moves by step each read while enabled, unless stuck; the
// configuration register reads all ones for its first busyReads, as AMD's SB700 in SMM.
struct FakeHpet {
    uint32_t words[HPET_SIZE / 4];
    uint32_t step;
    unsigned busyReads;
    unsigned configReads;
    uint64_t tsc;
};

static uint32_t fakeRead(void *context, unsigned offset) {
    struct FakeHpet *fake = context;
    if (offset == HPET_CFG && fake->configReads++ < fake->busyReads) {
        return UINT32_MAX;
    }
    if (offset == HPET_COUNTER && (fake->words[HPET_CFG / 4] & HPET_CFG_ENABLE) != 0) {
        fake->words[HPET_COUNTER / 4] += fake->step;
    }
    return fake->words[offset / 4];
}

static void fakeWrite(void *context, unsigned offset, uint32_t value) {
    struct FakeHpet *fake = context;
    fake->words[offset / 4] = value;
}

static uint64_t fakeTsc(void *context) {
    struct FakeHpet *fake = context;
    return fake->tsc += 1000;
}

// QEMU's HPET: 3 channels, a 64-bit counter, 100 MHz (10,000,000 fs), counting with legacy routing left on.
static struct FakeHpet qemuHpet(void) {
    struct FakeHpet fake = {.step = 7};
    fake.words[HPET_ID / 4] = 0x8086a201;
    fake.words[HPET_PERIOD / 4] = 10'000'000;
    fake.words[HPET_CFG / 4] = HPET_CFG_ENABLE | HPET_CFG_LEGACY;
    fake.words[HPET_COUNTER / 4] = 12345;
    fake.words[HPET_COUNTER / 4 + 1] = 1;
    for (unsigned channel = 0; channel < 3; channel++) {
        fake.words[hpetChannelConfig(channel) / 4] = HPET_TN_PERIODIC_CAP | HPET_TN_64BIT_CAP | HPET_TN_ENABLE;
    }
    return fake;
}

static struct Collected logged;
static struct LogConsole console;

static int start(struct FakeHpet *fake, struct Hpet *hpet) {
    const struct HpetRegisters registers = {.read = fakeRead, .write = fakeWrite, .readTsc = fakeTsc, .context = fake};
    logged = (struct Collected){0};
    collectFromNow(&kernelLog, &console, &logged);
    int error = hpetStart(hpet, &registers);
    logRemoveConsole(&kernelLog, &console);
    return error;
}

TEST(hpetStartsQemusHpet) {
    struct FakeHpet fake = qemuHpet();
    struct Hpet hpet;
    CHECK_EQUAL(start(&fake, &hpet), 0);
    CHECK_EQUAL(hpet.periodFs, 10'000'000u);
    CHECK_EQUAL(hpet.hz, 100'000'000u);
    CHECK_EQUAL(hpet.channels, 3u);
    CHECK(hpet.wide);
    CHECK_EQUAL(logged.length, 0u);
}

// Linux's hpet_enable: legacy routing off, each channel's enable, level and FSB bits off; the counter restarted from 0
// and left counting.
TEST(hpetStartClearsRoutingAndChannelsAndRestartsTheCounter) {
    struct FakeHpet fake = qemuHpet();
    fake.words[hpetChannelConfig(1) / 4] |= HPET_TN_LEVEL | HPET_TN_FSB;
    struct Hpet hpet;
    CHECK_EQUAL(start(&fake, &hpet), 0);
    CHECK_EQUAL(fake.words[HPET_CFG / 4], HPET_CFG_ENABLE);
    for (unsigned channel = 0; channel < 3; channel++) {
        CHECK_EQUAL(fake.words[hpetChannelConfig(channel) / 4], HPET_TN_PERIODIC_CAP | HPET_TN_64BIT_CAP);
    }
    CHECK(fake.words[HPET_COUNTER / 4] < 12345u);
    CHECK_EQUAL(fake.words[HPET_COUNTER / 4 + 1], 0u);
}

TEST(hpetStartWarnsOfConfigurationBitsLinuxDoesNotKnow) {
    struct FakeHpet fake = qemuHpet();
    fake.words[HPET_CFG / 4] |= 0x40;
    fake.words[hpetChannelConfig(2) / 4] |= 0x80;
    struct Hpet hpet;
    CHECK_EQUAL(start(&fake, &hpet), 0);
    CHECK(strstr(logged.text, "] hpet: Global config: Unknown bits 0x40\n") != nullptr);
    CHECK(strstr(logged.text, "] hpet: Channel #2 config: Unknown bits 0x80\n") != nullptr);
}

TEST(hpetReadsChannelsAndWidthFromItsCapabilities) {
    struct FakeHpet fake = qemuHpet();
    fake.words[HPET_ID / 4] = 0x10de0201 | (7u << HPET_ID_NUMBER_SHIFT);
    fake.words[HPET_ID / 4] &= ~HPET_ID_64BIT;
    struct Hpet hpet;
    CHECK_EQUAL(start(&fake, &hpet), 0);
    CHECK_EQUAL(hpet.channels, 8u);
    CHECK(!hpet.wide);
}

// Linux's hpet_cfg_working: all ones for a while is SMM still starting; for 1000 reads, no HPET.
TEST(hpetWaitsForAConfigurationRegisterReadingAllOnes) {
    struct FakeHpet fake = qemuHpet();
    fake.busyReads = HPET_CFG_TRIES - 1;
    struct Hpet hpet;
    CHECK_EQUAL(start(&fake, &hpet), 0);
    fake = qemuHpet();
    fake.busyReads = HPET_CFG_TRIES;
    CHECK_EQUAL(start(&fake, &hpet), -ENODEV);
    CHECK(strstr(logged.text, "] hpet: Config register invalid. Disabling HPET\n") != nullptr);
    CHECK_EQUAL(fake.words[HPET_CFG / 4], HPET_CFG_ENABLE | HPET_CFG_LEGACY);
}

// Linux's HPET_MIN_PERIOD and HPET_MAX_PERIOD, both allowed.
TEST(hpetRefusesAPeriodOutOfBounds) {
    struct Hpet hpet;
    const uint32_t periods[] = {HPET_MIN_PERIOD - 1, HPET_MIN_PERIOD, HPET_MAX_PERIOD, HPET_MAX_PERIOD + 1, 0};
    const int errors[] = {-ENODEV, 0, 0, -ENODEV, -ENODEV};
    for (unsigned i = 0; i < sizeof(periods) / sizeof(periods[0]); i++) {
        struct FakeHpet fake = qemuHpet();
        fake.words[HPET_PERIOD / 4] = periods[i];
        CHECK_EQUAL(start(&fake, &hpet), errors[i]);
    }
    CHECK(strstr(logged.text, "] hpet: period 0 fs, outside 100000-100000000: HPET disabled\n") != nullptr);
}

// 14.318 MHz chipsets: 69,841,279 fs; Linux truncates 10^15 over it, 14,318,179.6.
TEST(hpetRateIsTheTruncatedInverseOfItsPeriod) {
    struct FakeHpet fake = qemuHpet();
    fake.words[HPET_PERIOD / 4] = 69'841'279;
    struct Hpet hpet;
    CHECK_EQUAL(start(&fake, &hpet), 0);
    CHECK_EQUAL(hpet.hz, 14'318'179u);
}

// Linux's hpet_counting: 200,000 TSC cycles for the counter to move.
TEST(hpetRefusesACounterThatDoesNotCount) {
    struct FakeHpet fake = qemuHpet();
    fake.step = 0;
    struct Hpet hpet;
    CHECK_EQUAL(start(&fake, &hpet), -ENODEV);
    CHECK(strstr(logged.text, "] hpet: Counter not counting. HPET disabled\n") != nullptr);
    CHECK(fake.tsc >= HPET_COUNTING_CYCLES);
    CHECK(fake.tsc <= HPET_COUNTING_CYCLES + 2000);
}

// Linux's mwait_pc10_supported and the package C-state limit's low 4 bits at 8 (PC10) or more.
TEST(hpetPc10IsLookedForOnlyOnIntelWithMwaitSubstates) {
    const uint32_t ecx = 0x3, edx = 0x11142120;
    CHECK(hpetPc10Supported(true, true, ecx, edx));
    CHECK(!hpetPc10Supported(false, true, ecx, edx));
    CHECK(!hpetPc10Supported(true, false, ecx, edx));
    CHECK(!hpetPc10Supported(true, true, 0x1, edx));
    CHECK(!hpetPc10Supported(true, true, 0x2, edx));
    CHECK(!hpetPc10Supported(true, true, ecx, 0x01142120));
    CHECK(hpetPc10Enabled(0x1e008008));
    CHECK(!hpetPc10Enabled(0x1e008007));
    CHECK(hpetPc10Enabled(0xf));
}

// QEMU's HPET started and counting, its channel 0 an event device.
static struct FakeHpet fakeForEvents;
static struct HpetRegisters eventRegisters;

static struct HpetEvent startedEvent(uint32_t step) {
    fakeForEvents = qemuHpet();
    fakeForEvents.words[HPET_CFG / 4] = HPET_CFG_ENABLE;
    fakeForEvents.words[hpetChannelConfig(0) / 4] = HPET_TN_PERIODIC_CAP | HPET_TN_64BIT_CAP | HPET_TN_PERIODIC;
    fakeForEvents.step = step;
    eventRegisters =
        (struct HpetRegisters){.read = fakeRead, .write = fakeWrite, .readTsc = fakeTsc, .context = &fakeForEvents};
    struct HpetEvent event;
    CHECK_EQUAL(hpetEventStart(&event, &eventRegisters, fakeForEvents.words[HPET_ID / 4]), 0);
    return event;
}

static uint32_t eventWord(unsigned offset) {
    return fakeForEvents.words[offset / 4];
}

// Linux's legacy clockevent: the legacy route on, channel 0 one-shot in 32 bits, its interrupt off until armed.
TEST(hpetEventStartTakesTheLegacyRouteAndChannelZeroOneShot) {
    startedEvent(1);
    CHECK_EQUAL(eventWord(HPET_CFG), HPET_CFG_ENABLE | HPET_CFG_LEGACY);
    CHECK_EQUAL(eventWord(hpetChannelConfig(0)), HPET_TN_PERIODIC_CAP | HPET_TN_64BIT_CAP | HPET_TN_32BIT);
}

TEST(hpetEventStartRefusesAnHpetWithoutTheLegacyRoute) {
    struct FakeHpet fake = qemuHpet();
    const struct HpetRegisters registers = {.read = fakeRead, .write = fakeWrite, .readTsc = fakeTsc, .context = &fake};
    struct HpetEvent event;
    CHECK_EQUAL(hpetEventStart(&event, &registers, fake.words[HPET_ID / 4] & ~HPET_ID_LEGSUP), -ENODEV);
    CHECK_EQUAL(fake.words[HPET_CFG / 4] & HPET_CFG_LEGACY, HPET_CFG_LEGACY);
}

TEST(hpetEventArmSetsTheComparatorAheadAndTurnsItsInterruptOn) {
    struct HpetEvent event = startedEvent(1);
    uint32_t before = eventWord(HPET_COUNTER);
    CHECK_EQUAL(hpetEventArm(&event, 5000), 0u);
    CHECK_EQUAL(eventWord(hpetChannelComparator(0)), before + 1 + 5000);
    CHECK((eventWord(hpetChannelConfig(0)) & HPET_TN_ENABLE) != 0);
}

TEST(hpetEventArmClampsItsWait) {
    struct HpetEvent event = startedEvent(1);
    uint32_t before = eventWord(HPET_COUNTER);
    hpetEventArm(&event, 0);
    CHECK_EQUAL(eventWord(hpetChannelComparator(0)), before + 1 + HPET_MIN_PROG_DELTA);
    before = eventWord(HPET_COUNTER);
    hpetEventArm(&event, UINT64_MAX);
    CHECK_EQUAL(eventWord(hpetChannelComparator(0)), before + 1 + HPET_MAX_PROG_DELTA);
}

// A counter running 300 cycles a read, as an SMI between the read and the write: 192, then 384 leave under 128.
TEST(hpetEventArmTriesAgainWhenTheCounterRunsPast) {
    struct HpetEvent event = startedEvent(300);
    CHECK_EQUAL(hpetEventArm(&event, 0), 2u);
    int32_t left = (int32_t)(eventWord(hpetChannelComparator(0)) - eventWord(HPET_COUNTER));
    CHECK(left >= (int32_t)HPET_MIN_CYCLES);
}

// The 32-bit comparator wraps with the counter's low half: the check's difference is signed.
TEST(hpetEventArmAcrossTheCountersWrap) {
    struct HpetEvent event = startedEvent(1);
    fakeForEvents.words[HPET_COUNTER / 4] = UINT32_MAX - 100;
    CHECK_EQUAL(hpetEventArm(&event, 1000), 0u);
    CHECK_EQUAL(eventWord(hpetChannelComparator(0)), (uint32_t)(UINT32_MAX - 99 + 1000));
}

TEST(hpetEventStopTurnsTheInterruptOffAndArmTurnsItBackOn) {
    struct HpetEvent event = startedEvent(1);
    hpetEventArm(&event, 1000);
    hpetEventStop(&event);
    CHECK_EQUAL(eventWord(hpetChannelConfig(0)) & HPET_TN_ENABLE, 0u);
    CHECK(!event.enabled);
    hpetEventArm(&event, 1000);
    CHECK((eventWord(hpetChannelConfig(0)) & HPET_TN_ENABLE) != 0);
}

TEST(hpetCyclesForRoundsUp) {
    CHECK_EQUAL(hpetCyclesFor(1000, 100'000'000), 100u);
    CHECK_EQUAL(hpetCyclesFor(1001, 100'000'000), 101u);
    CHECK_EQUAL(hpetCyclesFor(1, 14'318'179), 1u);
    CHECK_EQUAL(hpetCyclesFor(0, 14'318'179), 0u);
    CHECK_EQUAL(hpetCyclesFor(UINT64_MAX, 100'000'000), UINT64_MAX / 10 + 1);
}
