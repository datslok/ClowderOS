// Placement on wake (sched/place.h) over queues whose state the tests set: which core runs what, how much is queued.
#include "sched/place.h"
#include "test.h"

#include <stdlib.h>

static constexpr unsigned CORES = 8;

static struct RunQueue queues[CORES];
static struct Thread idles[CORES];
static struct Thread running[CORES];
static struct RunQueue *table[CORES];
static struct SchedCores cores;

static void *allocate(void *, size_t size) {
    return calloc(1, size);
}

// 4 cores of 2 threads (core n % 4, thread n / 4); cores 0-1 under one cache, 2-3 another.
static const struct SchedPlace TWO_CACHES[CORES] = {
    {.core = 0, .cache = 0, .online = true}, {.core = 1, .cache = 0, .online = true},
    {.core = 2, .cache = 8, .online = true}, {.core = 3, .cache = 8, .online = true},
    {.core = 0, .cache = 0, .online = true}, {.core = 1, .cache = 0, .online = true},
    {.core = 2, .cache = 8, .online = true}, {.core = 3, .cache = 8, .online = true},
};

// The same 8 threads under one cache.
static const struct SchedPlace ONE_CACHE[CORES] = {
    {.core = 0, .online = true}, {.core = 1, .online = true}, {.core = 2, .online = true}, {.core = 3, .online = true},
    {.core = 0, .online = true}, {.core = 1, .online = true}, {.core = 2, .online = true}, {.core = 3, .online = true},
};

// Every core idle, each queue numbered and given the cores.
static void startCores(const struct SchedPlace places[]) {
    CHECK(schedTopologyBuild(&cores.topology, places, CORES, allocate, nullptr));
    cores.queues = table;
    for (unsigned core = 0; core < CORES; core++) {
        runQueueInit(&queues[core], &idles[core], (struct RunQueueHooks){}, 3'000'000);
        queues[core].number = core;
        queues[core].cores = &cores;
        table[core] = &queues[core];
        running[core] = (struct Thread){.queue = &queues[core]};
        fairEntityInit(&running[core].fair, 0);
    }
}

static void stopCores(void) {
    free(cores.topology.memory);
}

// core's load average, as other cores read it (sched/fair.h's fairLoadAt) at time 0.
static void setLoad(unsigned core, uint64_t load) {
    queues[core].fair.published.average.loadAvg = load;
}

// core runs a thread of nice 0, threads queued in all (the running one included), each of nice 0 and always queued.
static void makeBusy(unsigned core, unsigned threads) {
    queues[core].current = &running[core];
    queues[core].fair.current = &running[core].fair;
    queues[core].fair.queued = threads;
    queues[core].fair.load = threads * NICE_0_WEIGHT;
    setLoad(core, threads * NICE_0_WEIGHT);
}

// Each core named runs one thread.
#define BUSY(...)                                                                                                      \
    for (size_t index = 0; index < sizeof((unsigned[]){__VA_ARGS__}) / sizeof(unsigned); index++) {                    \
        makeBusy((unsigned[]){__VA_ARGS__}[index], 1);                                                                 \
    }

// core back to its idle thread, nothing queued.
static void makeIdle(unsigned core) {
    queues[core].current = &idles[core];
    queues[core].fair.current = nullptr;
    queues[core].fair.queued = 0;
    queues[core].fair.load = 0;
    setLoad(core, 0);
}

// A thread asleep, last run on previous, its load average a nice-0 thread's always queued until it slept.
static struct Thread sleeper(unsigned previous) {
    struct Thread thread = {.queue = &queues[previous], .recentCore = previous};
    fairEntityInit(&thread.fair, 0);
    thread.fair.average.loadAvg = NICE_0_WEIGHT;
    return thread;
}

// What runs on here: its thread when busy, else its idle thread (a wake from an interrupt).
static struct Thread *wakerOn(unsigned here) {
    return queues[here].current;
}

static unsigned place(unsigned here, struct Thread *thread) {
    return placeWake(&queues[here], wakerOn(here), thread, 0)->number;
}

TEST(aThreadBoundToItsCoreStaysThere) {
    startCores(TWO_CACHES);
    makeBusy(2, 1);
    struct Thread thread = sleeper(2);
    thread.pinned = true;
    CHECK_EQUAL(place(0, &thread), 2u);
    stopCores();
}

// Before the cores are known (schedStartCores), a thread wakes where it slept.
TEST(withoutTheCoresAThreadStays) {
    startCores(TWO_CACHES);
    queues[0].cores = nullptr;
    makeBusy(1, 1);
    struct Thread thread = sleeper(1);
    CHECK_EQUAL(place(0, &thread), 1u);
    stopCores();
}

// Linux's wake_affine_idle: woken from an idle core (an interrupt) sharing the cache with its busy previous core, the
// thread takes the idle one; with its previous core idle too, it stays there.
TEST(anIdleWakerSharingTheCacheTakesTheThread) {
    startCores(TWO_CACHES);
    makeBusy(1, 1);
    struct Thread thread = sleeper(1);
    CHECK_EQUAL(place(0, &thread), 0u);
    makeIdle(1);
    CHECK_EQUAL(place(0, &thread), 1u);
    stopCores();
}

// An idle waker under another cache is only weighed, by PELT's load: the thread's own, still in its previous core's
// sum, moves from there to here. Of nice 0, its 1024 here against the previous core's 2048 less it, x 108%: it comes.
// Of nice -5 (3121) it stays under its own cache, on its previous core's idle sibling; so does the light one when
// its share is all the previous core's load (the thread running there new, its average still near 0).
TEST(anIdleWakerUnderAnotherCacheIsWeighed) {
    startCores(TWO_CACHES);
    makeBusy(2, 1);
    struct Thread light = sleeper(2);
    setLoad(2, 2 * NICE_0_WEIGHT);
    CHECK_EQUAL(place(0, &light), 0u);
    setLoad(2, NICE_0_WEIGHT);
    CHECK_EQUAL(place(0, &light), 6u);
    struct Thread heavy = sleeper(2);
    fairEntityInit(&heavy.fair, -5);
    heavy.fair.average.loadAvg = 3121;
    setLoad(2, NICE_0_WEIGHT + 3121);
    CHECK_EQUAL(place(0, &heavy), 6u);
    stopCores();
}

// Its previous core idle: it stays, its cache still warm.
TEST(anIdlePreviousCoreKeepsTheThread) {
    startCores(TWO_CACHES);
    makeBusy(0, 1);
    struct Thread thread = sleeper(5);
    CHECK_EQUAL(place(0, &thread), 5u);
    stopCores();
}

// Running its idle thread is not idle with a wake on its list (Linux's ttwu_pending) or a thread queued not yet
// switched to: the previous core's sibling takes it.
TEST(aCoreWithWorkComingIsNotIdle) {
    startCores(TWO_CACHES);
    makeBusy(0, 1);
    struct Thread thread = sleeper(5);
    static struct LockFreeNode pending;
    lockFreePush(&queues[5].wakeList, &pending);
    CHECK_EQUAL(place(0, &thread), 1u);
    lockFreeTakeAll(&queues[5].wakeList);
    queues[5].fair.queued = 1;
    CHECK_EQUAL(place(0, &thread), 1u);
    stopCores();
}

// Linux's wake_affine_weight: to the waker's core when the previous one, the thread's share taken off, holds more
// than the waker's would with it, past the domain's half imbalance (117 a cache: 108%).
TEST(theWakersCoreTakesItWhenThePreviousIsLoaded) {
    startCores(TWO_CACHES);
    BUSY(0, 4, 5);
    makeBusy(1, 3);
    struct Thread thread = sleeper(1);
    CHECK_EQUAL(place(0, &thread), 0u);
    makeBusy(1, 1);
    CHECK_EQUAL(place(0, &thread), 1u);
    stopCores();
}

// Linux's select_idle_sibling over one cache of 4 cores of 2 threads: 0 and 1 busy, 6 busy, so 4, 5 and 2 are idle
// threads of busy cores and core 3 (threads 3 and 7) is wholly idle. Known to have idle cores, the scan finds core 3;
// not known, the previous core's idle sibling 4 first.
TEST(aWholeIdleCoreComesFirstWhenOneIsKnown) {
    startCores(ONE_CACHE);
    BUSY(0, 1, 6);
    struct Thread thread = sleeper(0);
    cores.topology.caches[0]->hasIdleCores = true;
    CHECK_EQUAL(place(0, &thread), 3u);
    cores.topology.caches[0]->hasIdleCores = false;
    CHECK_EQUAL(place(0, &thread), 4u);
    stopCores();
}

// No idle core and the previous core's sibling busy: the first idle thread after the target, wrapping.
TEST(otherwiseTheFirstIdleThreadAfterTheTarget) {
    startCores(ONE_CACHE);
    BUSY(0, 1, 4, 6);
    struct Thread thread = sleeper(0);
    CHECK_EQUAL(place(0, &thread), 2u);
    stopCores();
}

// A scan for an idle core that finds none clears the cache's flag, and settles for the first idle thread it saw.
TEST(aScanFindingNoIdleCoreClearsTheFlag) {
    startCores(ONE_CACHE);
    BUSY(0, 1, 2, 7);
    struct Thread thread = sleeper(0);
    cores.topology.caches[0]->hasIdleCores = true;
    CHECK_EQUAL(place(0, &thread), 5u);
    CHECK(!cores.topology.caches[0]->hasIdleCores);
    stopCores();
}

// Nothing idle in the cache: the target itself.
TEST(aFullCacheKeepsTheTarget) {
    startCores(TWO_CACHES);
    BUSY(0, 1, 4, 5);
    struct Thread thread = sleeper(1);
    CHECK_EQUAL(place(0, &thread), 1u);
    stopCores();
}

// Linux's recent_used_cpu: the core used before the previous one, idle and sharing the target's cache; each wake
// remembers the previous core as the next one's.
TEST(theCoreUsedBeforeIsTriedNext) {
    startCores(TWO_CACHES);
    makeBusy(0, 1);
    makeBusy(1, 1);
    struct Thread thread = sleeper(1);
    thread.recentCore = 5;
    CHECK_EQUAL(place(0, &thread), 5u);
    CHECK_EQUAL(thread.recentCore, 1u);
    stopCores();
}

// Tried before the scan, which from the busy target 1 would meet idle 4 first: woken from core 2 (another cache),
// 1 and 5 busy, the recent core 0 wins.
TEST(theCoreUsedBeforeComesBeforeTheScan) {
    startCores(TWO_CACHES);
    BUSY(1, 2, 5);
    struct Thread thread = sleeper(1);
    thread.recentCore = 0;
    CHECK_EQUAL(place(2, &thread), 0u);
    stopCores();
}

// Linux's wake_wide: a waker switching among many wakees (flips at least the cache's size times the wakee's, itself
// at least the cache's size) wakes each where it slept, not on its own core. The previous core's load holds the
// thread running there and the sleeper's share.
TEST(aWakerOfManyLeavesThemWhereTheySlept) {
    startCores(TWO_CACHES);
    makeBusy(2, 1);
    struct Thread thread = sleeper(2);
    setLoad(2, 2 * NICE_0_WEIGHT);
    CHECK_EQUAL(place(0, &thread), 0u);
    idles[0].wakeeFlips = 8;
    idles[0].lastWakee = &thread;
    thread.wakeeFlips = 4;
    CHECK_EQUAL(place(0, &thread), 0u);
    idles[0].wakeeFlips = 16;
    CHECK_EQUAL(place(0, &thread), 6u);
    stopCores();
}

// Linux's record_wakee: a flip each time the waker wakes another thread than the last, halved once a second.
TEST(wakeeFlipsCountChangesOfWakee) {
    startCores(TWO_CACHES);
    makeBusy(0, 1);
    struct Thread one = sleeper(0);
    struct Thread other = sleeper(0);
    struct Thread *waker = &running[0];
    placeWake(&queues[0], waker, &one, 1'000);
    placeWake(&queues[0], waker, &one, 2'000);
    CHECK_EQUAL(waker->wakeeFlips, 1u);
    placeWake(&queues[0], waker, &other, 3'000);
    placeWake(&queues[0], waker, &one, 4'000);
    CHECK_EQUAL(waker->wakeeFlips, 3u);
    placeWake(&queues[0], waker, &one, 1'000'004'001);
    CHECK_EQUAL(waker->wakeeFlips, 1u);
    stopCores();
}

// Linux's per-CPU kthread rule: a thread bound to its core, alone there, waking one that slept there keeps it (the
// work it queued is done, as an I/O completion), though another core is idle.
TEST(aBoundWakerAloneKeepsItsWakee) {
    startCores(TWO_CACHES);
    makeBusy(1, 1);
    running[1].pinned = true;
    struct Thread thread = sleeper(1);
    CHECK_EQUAL(place(1, &thread), 1u);
    makeBusy(1, 2);
    CHECK_EQUAL(place(1, &thread), 5u);
    makeBusy(1, 1);
    running[1].pinned = false;
    CHECK_EQUAL(place(1, &thread), 5u);
    stopCores();
}

// Linux's update_idle_core: a thread going idle marks its cache as holding an idle core when all its siblings are.
TEST(aCoreGoingIdleMarksItsCache) {
    startCores(ONE_CACHE);
    makeBusy(5, 1);
    placeCoreIdle(&queues[1]);
    CHECK(!cores.topology.caches[0]->hasIdleCores);
    placeCoreIdle(&queues[2]);
    CHECK(cores.topology.caches[0]->hasIdleCores);
    stopCores();
}
