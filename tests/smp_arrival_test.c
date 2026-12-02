#include "smp/start.h"
#include "test.h"

// A clock that moves 1 ms each read, and can make a core arrive at a given read, as a core would while the boot core
// waits.
static uint64_t fakeNow_ns;
static unsigned reads;
static unsigned arriveAtRead;
static struct SmpCoreStart *late;

static uint64_t fakeClock(void) {
    reads++;
    if (late != nullptr && reads == arriveAtRead) {
        __atomic_store_n(&late->arrived, 1, __ATOMIC_RELEASE);
    }
    fakeNow_ns += 1'000'000;
    return fakeNow_ns;
}

static void resetClock(void) {
    fakeNow_ns = 0;
    reads = 0;
    arriveAtRead = 0;
    late = nullptr;
}

TEST(coresThatArrivedEndTheWaitAtOnce) {
    resetClock();
    struct SmpCoreStart cores[2] = {{.arrived = 1}, {.arrived = 1}};
    struct SmpCoreStart *starts[] = {&cores[0], &cores[1]};
    CHECK_EQUAL(smpWaitForArrivals(starts, 2, fakeClock, 10'000'000'000), 0u);
    CHECK(reads <= 2);
}

// Linux waits 10 s for a core (cpuhp_wait_for_sync_state), then gives it up; the count says how many never came.
TEST(aCoreThatNeverArrivesIsGivenUpAfterTheTimeout) {
    resetClock();
    struct SmpCoreStart cores[3] = {{.arrived = 1}, {.arrived = 0}, {.arrived = 1}};
    struct SmpCoreStart *starts[] = {&cores[0], &cores[1], &cores[2]};
    CHECK_EQUAL(smpWaitForArrivals(starts, 3, fakeClock, 50'000'000), 1u);
    CHECK(fakeNow_ns >= 50'000'000);
    CHECK(fakeNow_ns <= 52'000'000);
}

TEST(aCoreArrivingDuringTheWaitIsCounted) {
    resetClock();
    struct SmpCoreStart cores[2] = {{.arrived = 1}, {.arrived = 0}};
    struct SmpCoreStart *starts[] = {&cores[0], &cores[1]};
    late = &cores[1];
    arriveAtRead = 20;
    CHECK_EQUAL(smpWaitForArrivals(starts, 2, fakeClock, 10'000'000'000), 0u);
    CHECK(reads >= 20);
    CHECK(reads < 25);
}

TEST(noCoresNoWait) {
    resetClock();
    CHECK_EQUAL(smpWaitForArrivals(nullptr, 0, fakeClock, 10'000'000'000), 0u);
}
