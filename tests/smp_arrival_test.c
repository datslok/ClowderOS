#include "smp/start.h"
#include "test.h"

// A clock that moves 1 ms each read, and can move a core to a step at a given read, as a core would while the boot
// core waits.
static uint64_t fakeNow_ns;
static unsigned reads;
static unsigned stepAtRead;
static struct SmpCoreStart *late;

static uint64_t fakeClock(void) {
    reads++;
    if (late != nullptr && reads == stepAtRead) {
        __atomic_store_n(&late->step, SMP_STEP_ONLINE, __ATOMIC_RELEASE);
    }
    fakeNow_ns += 1'000'000;
    return fakeNow_ns;
}

static void resetClock(void) {
    fakeNow_ns = 0;
    reads = 0;
    stepAtRead = 0;
    late = nullptr;
}

TEST(coresThatArrivedEndTheWaitAtOnce) {
    resetClock();
    struct SmpCoreStart cores[2] = {{.step = SMP_STEP_ARRIVED}, {.step = SMP_STEP_ONLINE}};
    struct SmpCoreStart *starts[] = {&cores[0], &cores[1]};
    CHECK_EQUAL(smpWaitForStep(starts, 2, SMP_STEP_ARRIVED, fakeClock, 10'000'000'000), 0u);
    CHECK(reads <= 2);
}

// Linux waits 10 s for a core (cpuhp_wait_for_sync_state), then gives it up; the count says how many never came.
TEST(aCoreThatNeverArrivesIsGivenUpAfterTheTimeout) {
    resetClock();
    struct SmpCoreStart cores[3] = {{.step = SMP_STEP_ARRIVED}, {.step = 0}, {.step = SMP_STEP_ARRIVED}};
    struct SmpCoreStart *starts[] = {&cores[0], &cores[1], &cores[2]};
    CHECK_EQUAL(smpWaitForStep(starts, 3, SMP_STEP_ARRIVED, fakeClock, 50'000'000), 1u);
    CHECK(fakeNow_ns >= 50'000'000);
    CHECK(fakeNow_ns <= 52'000'000);
}

// Online is a step past arrived: an arrived core is still waited for.
TEST(aCoreReachingTheStepDuringTheWaitIsCounted) {
    resetClock();
    struct SmpCoreStart cores[2] = {{.step = SMP_STEP_ONLINE}, {.step = SMP_STEP_ARRIVED}};
    struct SmpCoreStart *starts[] = {&cores[0], &cores[1]};
    late = &cores[1];
    stepAtRead = 20;
    CHECK_EQUAL(smpWaitForStep(starts, 2, SMP_STEP_ONLINE, fakeClock, 10'000'000'000), 0u);
    CHECK(reads >= 20);
    CHECK(reads < 25);
}

TEST(noCoresNoWait) {
    resetClock();
    CHECK_EQUAL(smpWaitForStep(nullptr, 0, SMP_STEP_ONLINE, fakeClock, 10'000'000'000), 0u);
}
