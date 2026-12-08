#include "lib/bitmap.h"
#include "smp/stop.h"
#include "test.h"

// Stopping the other cores as Linux's native_stop_other_cpus (smp/stop.h): the stop vector first, 1 s, then NMIs to
// the cores left, 10 ms. The cores here answer from the fake sends; the clock moves 1 ms each time it is read.

static constexpr unsigned CORES = 4;
static const uint32_t APIC_IDS[CORES] = {0, 2, 4, 6};

static uint64_t online[1];
static uint64_t pending[1];
static struct SmpStop stop;
static uint64_t clock_ns;
// What each core does when sent the stop vector or an NMI, and what it was sent.
static bool answersStop[CORES];
static bool answersNmi[CORES];
static unsigned stopsSent[CORES];
static unsigned nmisSent[CORES];

static unsigned coreOf(uint32_t apicId) {
    return apicId / 2;
}

static void sendStop(uint32_t apicId) {
    stopsSent[coreOf(apicId)]++;
    if (answersStop[coreOf(apicId)]) {
        smpStopMark(&stop, coreOf(apicId));
    }
}

static void sendNmi(uint32_t apicId) {
    nmisSent[coreOf(apicId)]++;
    if (answersNmi[coreOf(apicId)]) {
        smpStopMark(&stop, coreOf(apicId));
    }
}

static uint64_t now(void) {
    clock_ns += 1'000'000;
    return clock_ns;
}

static const struct SmpStopOps OPS = {.sendStop = sendStop, .sendNmi = sendNmi, .now = now};

// Every core online; each answers the stop vector unless told otherwise.
static void setUp(void) {
    online[0] = (1u << CORES) - 1;
    pending[0] = 0;
    stop = (struct SmpStop){
        .ops = &OPS, .online = online, .pending = pending, .apicIds = APIC_IDS, .possible = CORES, .stopping = -1};
    clock_ns = 0;
    for (unsigned core = 0; core < CORES; core++) {
        answersStop[core] = true;
        answersNmi[core] = true;
        stopsSent[core] = 0;
        nmisSent[core] = 0;
    }
}

TEST(theStopVectorGoesToEveryOtherOnlineCore) {
    setUp();
    bitmapClear(online, 3);
    struct SmpStopResult result = smpStopOthers(&stop, 1);
    CHECK(result.first);
    CHECK(!result.byNmi);
    CHECK_EQUAL(result.left, 0);
    CHECK_EQUAL(stopsSent[0], 1);
    CHECK_EQUAL(stopsSent[1], 0);
    CHECK_EQUAL(stopsSent[2], 1);
    CHECK_EQUAL(stopsSent[3], 0);
    CHECK_EQUAL(nmisSent[0] + nmisSent[2], 0);
}

// A stopped core is offline: only the stopping core is left online.
TEST(stoppedCoresGoOffline) {
    setUp();
    smpStopOthers(&stop, 0);
    CHECK_EQUAL(online[0], 1);
    CHECK_EQUAL(pending[0], 0);
}

// A core with interrupts off never takes the stop vector: after 1 s it gets an NMI, and only it.
TEST(aCoreDeafToTheStopVectorGetsAnNmiAfterASecond) {
    setUp();
    answersStop[2] = false;
    struct SmpStopResult result = smpStopOthers(&stop, 0);
    CHECK(result.byNmi);
    CHECK_EQUAL(result.left, 0);
    CHECK_EQUAL(nmisSent[2], 1);
    CHECK_EQUAL(nmisSent[1] + nmisSent[3], 0);
    CHECK(clock_ns >= SMP_STOP_WAIT_NS);
    CHECK(clock_ns < SMP_STOP_WAIT_NS + 3'000'000);
}

// A boot test's longer wait comes before the NMI.
TEST(aBootTestsWaitHoldsTheNmiBack) {
    setUp();
    answersStop[2] = false;
    stop.testWait_ns = 2'000'000'000;
    smpStopOthers(&stop, 0);
    CHECK_EQUAL(nmisSent[2], 1);
    CHECK(clock_ns >= SMP_STOP_WAIT_NS + 2'000'000'000);
}

// Nothing waited for when every core stopped at once.
TEST(noWaitWhenEveryCoreStopsAtOnce) {
    setUp();
    smpStopOthers(&stop, 0);
    CHECK(clock_ns < 3'000'000);
}

// A core deaf to both is given up after Linux's 10 ms more, and counted.
TEST(aCoreDeafToBothIsGivenUpAfterTenMilliseconds) {
    setUp();
    answersStop[3] = false;
    answersNmi[3] = false;
    struct SmpStopResult result = smpStopOthers(&stop, 0);
    CHECK(result.byNmi);
    CHECK_EQUAL(result.left, 1);
    CHECK(clock_ns >= SMP_STOP_WAIT_NS + SMP_STOP_NMI_WAIT_NS);
    CHECK(clock_ns < SMP_STOP_WAIT_NS + SMP_STOP_NMI_WAIT_NS + 3'000'000);
}

// Linux's nonmi_ipi: the stop vector only.
TEST(noNmiSendsNone) {
    setUp();
    stop.noNmi = true;
    answersStop[2] = false;
    struct SmpStopResult result = smpStopOthers(&stop, 0);
    CHECK(!result.byNmi);
    CHECK_EQUAL(result.left, 1);
    CHECK_EQUAL(nmisSent[2], 0);
}

// Linux's stopping_cpu: a second caller stops no one, and is told it was not first.
TEST(onlyTheFirstCallerStopsTheOthers) {
    setUp();
    smpStopOthers(&stop, 0);
    online[0] = (1u << CORES) - 1;
    for (unsigned core = 0; core < CORES; core++) {
        stopsSent[core] = 0;
    }
    struct SmpStopResult result = smpStopOthers(&stop, 2);
    CHECK(!result.first);
    CHECK_EQUAL(stopsSent[0] + stopsSent[1] + stopsSent[2] + stopsSent[3], 0);
}

// An NMI stops a core only while another core is stopping the others, and never the stopping core itself.
TEST(anNmiIsAStopOnlyDuringAStopAndNotOnTheStopper) {
    setUp();
    CHECK(!smpStopWanted(&stop, 1));
    answersStop[1] = false;
    answersNmi[1] = false;
    smpStopOthers(&stop, 0);
    CHECK(smpStopWanted(&stop, 1));
    CHECK(!smpStopWanted(&stop, 0));
}
