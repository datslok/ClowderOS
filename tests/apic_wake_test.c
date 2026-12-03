#include "arch/apic.h"
#include "irq/apic.h"
#include "lib/errno.h"
#include "test.h"

// Everything the wake does to the APIC and the clock, in order: register writes, IPIs and waits.
enum WakeEventKind { WAKE_WRITE, WAKE_IPI, WAKE_DELAY };

struct WakeEvent {
    enum WakeEventKind kind;
    uint32_t first;
    uint64_t second;
};

static constexpr size_t EVENTS_MOST = 64;

static struct {
    uint32_t version;
    // The ESR's value latched at its next write; from which IPI on errors appear, or the one IPI that raises one
    // (0: none).
    uint32_t esr;
    uint32_t errors;
    unsigned errorsFromIpi;
    unsigned errorsAtIpi;
    // The ICR never goes idle.
    bool stuck;
    unsigned ipis;
    uint64_t delayedUs;
    struct WakeEvent events[EVENTS_MOST];
    size_t count;
} wake;

static void record(enum WakeEventKind kind, uint32_t first, uint64_t second) {
    if (wake.count < EVENTS_MOST) {
        wake.events[wake.count++] = (struct WakeEvent){.kind = kind, .first = first, .second = second};
    }
}

static uint32_t wakeRead(void *, enum ApicRegister reg) {
    if (reg == APIC_VERSION) {
        return wake.version;
    }
    if (reg == APIC_ESR) {
        return wake.esr;
    }
    if (reg == APIC_ICR_LOW) {
        return wake.stuck ? APIC_DELIVERY_PENDING : 0;
    }
    return 0;
}

// The SDM's ESR: a write latches the errors seen since the last one.
static void wakeWrite(void *, enum ApicRegister reg, uint32_t value) {
    record(WAKE_WRITE, reg, value);
    if (reg == APIC_ESR) {
        wake.esr = wake.errors;
        wake.errors = 0;
    }
}

static void wakeSendIpi(void *, uint32_t destination, uint32_t command) {
    record(WAKE_IPI, command, destination);
    wake.ipis++;
    if ((wake.errorsFromIpi != 0 && wake.ipis >= wake.errorsFromIpi) || wake.ipis == wake.errorsAtIpi) {
        wake.errors = 0x40;
    }
}

static void wakeDelay(uint64_t us) {
    record(WAKE_DELAY, 0, us);
    wake.delayedUs += us;
}

static const struct ApicOps WAKE_OPS = {.read = wakeRead, .write = wakeWrite, .sendIpi = wakeSendIpi};
static const struct Apic WAKE_APIC = {.ops = &WAKE_OPS};

// A Kaby Lake's version, 6 LVTs past the first: Linux's maxlvt 6, so the ESR is written before it is read.
static void wakeReset(uint32_t version) {
    wake = (typeof(wake)){};
    wake.version = version;
}

static constexpr uint32_t MODERN_VERSION = 0x00060015;
static constexpr uint32_t INIT_ASSERT = APIC_LEVEL_TRIGGERED | APIC_ICR_ASSERT | APIC_DELIVERY_INIT;
static constexpr uint32_t INIT_DEASSERT = APIC_LEVEL_TRIGGERED | APIC_DELIVERY_INIT;
static constexpr uint32_t STARTUP = APIC_DELIVERY_STARTUP | 0x9e;

static void checkEvent(size_t index, enum WakeEventKind kind, uint32_t first, uint64_t second) {
    REQUIRE(index < wake.count);
    CHECK_EQUAL((int)wake.events[index].kind, (int)kind);
    CHECK_EQUAL(wake.events[index].first, first);
    CHECK_EQUAL(wake.events[index].second, second);
}

// Linux's sequence on a modern CPU, event by event: no INIT delay, then 10 us + 10 us around each STARTUP.
TEST(aCoreIsWokenAsLinuxWakesIt) {
    wakeReset(MODERN_VERSION);
    const struct ApicWakeDelays delays = {.delayUs = wakeDelay, .initUs = 0};
    REQUIRE_EQUAL(apicWakeCore(&WAKE_APIC, 5, 0x9e, &delays), 0);
    size_t i = 0;
    checkEvent(i++, WAKE_WRITE, APIC_ESR, 0);
    checkEvent(i++, WAKE_IPI, INIT_ASSERT, 5);
    checkEvent(i++, WAKE_DELAY, 0, 0);
    checkEvent(i++, WAKE_IPI, INIT_DEASSERT, 5);
    for (int startup = 0; startup < 2; startup++) {
        checkEvent(i++, WAKE_WRITE, APIC_ESR, 0);
        checkEvent(i++, WAKE_IPI, STARTUP, 5);
        checkEvent(i++, WAKE_DELAY, 0, 10);
        checkEvent(i++, WAKE_DELAY, 0, 10);
        checkEvent(i++, WAKE_WRITE, APIC_ESR, 0);
    }
    CHECK_EQUAL(wake.count, i);
}

// Older CPUs: Linux's 10 ms after INIT, then 300 us and 200 us around each STARTUP.
TEST(anOldCpuGetsTheOldWaits) {
    wakeReset(MODERN_VERSION);
    const struct ApicWakeDelays delays = {.delayUs = wakeDelay, .initUs = 10'000};
    REQUIRE_EQUAL(apicWakeCore(&WAKE_APIC, 5, 0x9e, &delays), 0);
    checkEvent(2, WAKE_DELAY, 0, 10'000);
    checkEvent(6, WAKE_DELAY, 0, 300);
    checkEvent(7, WAKE_DELAY, 0, 200);
    CHECK_EQUAL(wake.delayedUs, 10'000ull + 2 * (300 + 200));
}

// The Pentium's erratum 3AP: the ESR is written before reading only past 3 LVTs.
TEST(theEsrIsNotWrittenWithFewLvts) {
    wakeReset(0x00030014);
    const struct ApicWakeDelays delays = {.delayUs = wakeDelay};
    REQUIRE_EQUAL(apicWakeCore(&WAKE_APIC, 5, 0x9e, &delays), 0);
    for (size_t i = 0; i < wake.count; i++) {
        CHECK(wake.events[i].kind != WAKE_WRITE);
    }
    CHECK_EQUAL(wake.ipis, 4u);
}

// An error the ESR latches after the first STARTUP stops the wake there, as Linux's loop breaks.
TEST(aDeliveryErrorStopsTheWake) {
    wakeReset(MODERN_VERSION);
    wake.errorsFromIpi = 3;
    const struct ApicWakeDelays delays = {.delayUs = wakeDelay};
    CHECK_EQUAL(apicWakeCore(&WAKE_APIC, 5, 0x9e, &delays), -EIO);
    CHECK_EQUAL(wake.ipis, 3u);
}

// An error the INIT raised is cleared by the ESR's write before the STARTUP: it is not the STARTUP's.
TEST(anInitsErrorIsNotTheStartups) {
    wakeReset(MODERN_VERSION);
    wake.errorsAtIpi = 1;
    const struct ApicWakeDelays delays = {.delayUs = wakeDelay};
    CHECK_EQUAL(apicWakeCore(&WAKE_APIC, 5, 0x9e, &delays), 0);
    CHECK_EQUAL(wake.ipis, 4u);
}

// An ICR busy past Linux's 100 ms (1000 polls 100 us apart) is never delivered: given up after the first STARTUP.
TEST(aBusyIcrIsGivenUpAfter100Ms) {
    wakeReset(MODERN_VERSION);
    wake.stuck = true;
    const struct ApicWakeDelays delays = {.delayUs = wakeDelay};
    CHECK_EQUAL(apicWakeCore(&WAKE_APIC, 5, 0x9e, &delays), -EIO);
    CHECK_EQUAL(wake.ipis, 3u);
    // Three waits of 100 ms: after the INIT's assert, its deassert, and the STARTUP; then its own 20 us.
    CHECK_EQUAL(wake.delayedUs, 3 * 100'000ull + 20);
}
