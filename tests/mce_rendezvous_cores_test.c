// Intel's broadcast #MC on four real Windows threads standing in for cores (mce/rendezvous.c), each with its own banks:
// whoever arrives first is the Monarch, and every core reaches the one verdict. The clock is fake, moved 100 ns by each
// pause of any core's waits.
#include <string.h>

#include "log/log.h"
#include "mce/mce.h"
#include "test.h"
#include "thread_helpers.h"

static constexpr unsigned CORES = 4;
static constexpr unsigned BANKS = 10;
static constexpr uint64_t CAP = BANKS | MCG_CAP_CTL_PRESENT | MCG_CAP_SER;
static constexpr uint64_t MCG_GOOD = MCG_STATUS_RIPV | MCG_STATUS_EIPV | MCG_STATUS_MCIP;
static constexpr uint64_t SURVIVABLE = MCI_STATUS_VAL | MCI_STATUS_UC | MCI_STATUS_EN | MCI_STATUS_S;
static constexpr uint64_t FATAL = SURVIVABLE | MCI_STATUS_PCC;

// Each core's MSRs: MCG_STATUS and its banks' CTL, STATUS, ADDR and MISC.
struct FakeCore {
    uint64_t mcgStatus;
    uint64_t banks[BANKS][4];
};
static struct FakeCore fakes[CORES];

static uint64_t *reach(void *context, uint32_t msr) {
    struct FakeCore *fake = context;
    if (msr == MSR_MCG_STATUS) {
        return &fake->mcgStatus;
    }
    if (msr >= MSR_MC0_CTL && msr < MSR_MC0_CTL + 4 * BANKS) {
        return &fake->banks[(msr - MSR_MC0_CTL) / 4][(msr - MSR_MC0_CTL) % 4];
    }
    return nullptr;
}

static uint64_t fakeRead(void *context, uint32_t msr) {
    uint64_t *value = reach(context, msr);
    return msr == MSR_MCG_CAP ? CAP : value != nullptr ? *value : 0;
}

static void fakeWrite(void *context, uint32_t msr, uint64_t value) {
    uint64_t *slot = reach(context, msr);
    if (slot != nullptr) {
        *slot = value;
    }
}

static void fakeEnable(void *) {}

static uint32_t fakeApicRead(void *, uint32_t) {
    return 0;
}

static void fakeApicWrite(void *, uint32_t, uint32_t) {}

static uint64_t fakeReadTsc(void *) {
    return 0;
}

static const struct MceOps FAKE_OPS = {.read = fakeRead,
                                       .write = fakeWrite,
                                       .enable = fakeEnable,
                                       .apicRead = fakeApicRead,
                                       .apicWrite = fakeApicWrite,
                                       .readTsc = fakeReadTsc};

static struct MceCore cores[CORES];
static struct MceShared shared;
static struct MceRendezvous rendezvous;
static uint64_t missing[1];
static uint64_t clock_ns;
static char logStorage[4096];
static struct Log log;

static struct MceCore *coreNumbered(unsigned number) {
    return &cores[number];
}

static bool isOnline(unsigned number) {
    return number < CORES;
}

static unsigned onlineCount(void) {
    return CORES;
}

static uint64_t readClock(void) {
    return __atomic_load_n(&clock_ns, __ATOMIC_RELAXED);
}

static void relax(void) {
    __atomic_add_fetch(&clock_ns, 100, __ATOMIC_RELAXED);
    testThreadYield();
}

static const struct MceRendezvousOps OPS = {
    .core = coreNumbered, .online = isOnline, .onlineCount = onlineCount, .now = readClock, .relax = relax};

// Four Skylake cores started, their banks empty, the rendezvous between #MCs.
static void setUp(void) {
    memset(fakes, 0, sizeof(fakes));
    mceConfig = MCE_CONFIG_DEFAULT;
    shared = (struct MceShared){};
    clock_ns = 0;
    log = (struct Log){.buffer = {.storage = logStorage, .size = sizeof(logStorage)}};
    missing[0] = 0;
    rendezvous = (struct MceRendezvous){.ops = &OPS, .possible = CORES, .missing = missing};
    mceRendezvousInit(&rendezvous);
    for (unsigned number = 0; number < CORES; number++) {
        cores[number] = (struct MceCore){
            .ops = &FAKE_OPS,
            .context = &fakes[number],
            .cpu = {.available = true, .vendor = MCE_VENDOR_INTEL, .family = 6, .model = 0x5e, .cpu = number},
            .config = &mceConfig,
            .shared = &shared,
            .log = &log,
            .rendezvous = &rendezvous,
        };
        REQUIRE(mceStartCore(&cores[number]));
    }
}

struct Run {
    unsigned number;
    bool survived;
    struct McePanic verdict;
};

static void takeMachineCheck(void *argument) {
    struct Run *run = argument;
    fakes[run->number].mcgStatus = MCG_GOOD;
    struct MceRegisters registers = {.ip = 0xffffffff80001234, .cs = 0x10};
    run->survived = mceHandle(&cores[run->number], &registers, &run->verdict);
}

// Every core takes the broadcast #MC at once, each on its own thread.
static void broadcast(struct Run runs[CORES]) {
    struct TestThread *threads[CORES];
    for (unsigned number = 0; number < CORES; number++) {
        runs[number] = (struct Run){.number = number};
        threads[number] = testThreadStart(takeMachineCheck, &runs[number]);
        REQUIRE(threads[number] != nullptr);
    }
    for (unsigned number = 0; number < CORES; number++) {
        REQUIRE(testThreadJoin(threads[number]));
    }
}

TEST(everyCoreSurvivesASurvivableBroadcast) {
    setUp();
    for (unsigned number = 0; number < CORES; number++) {
        fakes[number].banks[number][1] = SURVIVABLE;
    }
    struct Run runs[CORES];
    broadcast(runs);
    for (unsigned number = 0; number < CORES; number++) {
        CHECK(runs[number].survived);
        CHECK_EQUAL(fakes[number].banks[number][1], 0u);
        CHECK_EQUAL(fakes[number].mcgStatus, 0u);
        CHECK(mcePending(&cores[number]));
    }
    CHECK_EQUAL(rendezvous.callin, 0);
    CHECK_EQUAL(rendezvous.executing, 0);
    CHECK_EQUAL(missing[0], 0xfu);
}

// One core's fatal error: the Monarch alone panics, with that core's record; the others wait for its panic.
TEST(oneCoresFatalErrorPanicsOnce) {
    setUp();
    fakes[2].banks[3][1] = FATAL;
    struct Run runs[CORES];
    broadcast(runs);
    unsigned panics = 0;
    unsigned waits = 0;
    for (unsigned number = 0; number < CORES; number++) {
        CHECK(!runs[number].survived);
        if (runs[number].verdict.waitForPanic) {
            waits++;
            continue;
        }
        panics++;
        CHECK_EQUAL(runs[number].verdict.message, "Fatal machine check");
        CHECK(runs[number].verdict.finalCore == &cores[2]);
        CHECK_EQUAL(runs[number].verdict.final.bank, 3u);
    }
    CHECK_EQUAL(panics, 1u);
    CHECK_EQUAL(waits, CORES - 1);
    CHECK_EQUAL(fakes[2].banks[3][1], FATAL);
}
