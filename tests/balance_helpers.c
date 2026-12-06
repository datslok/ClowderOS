// Run queues for the balance tests (tests/balance_helpers.h).
#include "balance_helpers.h"

#include "arch/interrupt_flag.h"
#include "arch/preempt.h"
#include "arch/spinlock.h"
#include "fake_core.h"
#include "fake_preempt.h"
#include "test.h"

#include <stdlib.h>
#include <string.h>

struct RunQueue queues[CORES];
struct Thread threads[CORES][PER_CORE];
struct SchedCores cores;
uint64_t clockNs;
uint64_t clockStep;
unsigned kicksSent[CORES];

static struct Thread idles[CORES];
static struct Thread blocked[CORES];
static struct RunQueue *table[CORES];
static uint64_t masks[CORES];
static uint64_t idleMap[1];

const struct SchedPlace TWO_CACHES[CORES] = {
    {.core = 0, .cache = 0, .online = true}, {.core = 1, .cache = 0, .online = true},
    {.core = 2, .cache = 8, .online = true}, {.core = 3, .cache = 8, .online = true},
    {.core = 0, .cache = 0, .online = true}, {.core = 1, .cache = 0, .online = true},
    {.core = 2, .cache = 8, .online = true}, {.core = 3, .cache = 8, .online = true},
};

const struct SchedPlace PLAIN[CORES] = {
    {.core = 0, .online = true}, {.core = 1, .online = true}, {.core = 2, .online = true}, {.core = 3, .online = true},
    {.core = 4, .online = true}, {.core = 5, .online = true}, {.core = 6, .online = true}, {.core = 7, .online = true},
};

static uint64_t fakeNow(void *) {
    clockNs += clockStep;
    return clockNs;
}

// The context is the queue's core number.
static void fakeKick(void *context, struct RunQueue *) {
    kicksSent[(uintptr_t)context]++;
}

static void *allocate(void *, size_t size) {
    return calloc(1, size);
}

void startCores(const struct SchedPlace places[]) {
    clockNs = 10 * SECOND;
    clockStep = 0;
    REQUIRE(schedTopologyBuild(&cores.topology, places, CORES, allocate, nullptr));
    idleMap[0] = 0;
    cores.queues = table;
    cores.balanceMasks = masks;
    cores.idleCores = idleMap;
    cores.nextIdleBalance = 0;
    cores.overloaded = false;
    memset(threads, 0, sizeof(threads));
    memset(kicksSent, 0, sizeof(kicksSent));
    for (unsigned core = 0; core < CORES; core++) {
        runQueueInit(&queues[core], &idles[core],
                     (struct RunQueueHooks){.now = fakeNow, .kick = fakeKick, .context = (void *)(uintptr_t)core},
                     3 * MS);
        queues[core].number = core;
        queues[core].cores = &cores;
        table[core] = &queues[core];
    }
    fakeInterruptsOn = false;
    clearNeedResched();
    fakePreempt = (struct FakePreempt){};
}

void stopCores(void) {
    free(cores.topology.memory);
    fakeCoreUseQueue(nullptr);
    fakeInterruptsOn = true;
    clearNeedResched();
    fakePreempt = (struct FakePreempt){};
}

void fillNice(unsigned core, unsigned count, int nice) {
    struct RunQueue *queue = &queues[core];
    uint64_t queuedAt = clockNs - SETTLE_NS;
    for (unsigned index = 0; index < count; index++) {
        struct Thread *thread = &threads[core][index];
        *thread = (struct Thread){.queue = queue};
        fairEntityInit(&thread->fair, nice);
        fairEnqueue(&queue->fair, &thread->fair, true, queuedAt);
        if (queue->fair.queued == 2) {
            balanceQueuedSecond(queue);
        }
    }
    fairSetNext(&queue->fair, &threads[core][0].fair, queuedAt);
    queue->current = &threads[core][0];
    threads[core][0].onCore = true;
}

void fill(unsigned core, unsigned count) {
    fillNice(core, count, 0);
}

void setPelt(unsigned core, uint64_t load, uint64_t runnable, uint64_t util) {
    struct PeltAverage *average = &queues[core].fair.published.average;
    average->lastUpdate = clockNs;
    average->loadAvg = load;
    average->runnableAvg = runnable;
    average->utilAvg = util;
}

bool idleOn(unsigned core) {
    blocked[core] = (struct Thread){.queue = &queues[core], .onCore = true};
    queues[core].current = &blocked[core];
    spinLock(&queues[core].lock);
    bool pulled = balanceNewIdle(&queues[core]);
    spinUnlock(&queues[core].lock);
    return pulled;
}

struct Thread *heldBy(unsigned core) {
    struct FairEntity *entity = fairColdest(&queues[core].fair);
    return entity != nullptr ? (struct Thread *)((char *)entity - offsetof(struct Thread, fair)) : nullptr;
}

bool pulledFrom(unsigned core, unsigned from, unsigned index) {
    return queues[core].fair.queued == 1 && heldBy(core) == &threads[from][index] &&
           threads[from][index].queue == &queues[core] && threads[from][index].fair.onQueue;
}
