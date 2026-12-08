#include "sched/thread_id.h"

#include "lib/errno.h"

// Linux's PID_MAX_DEFAULT, PIDS_PER_CPU_DEFAULT and PID_MAX_LIMIT (include/linux/threads.h).
static constexpr uint32_t END_DEFAULT = 32'768;
static constexpr uint32_t END_PER_CORE = 1024;
static constexpr uint32_t END_MOST = 4'194'304;

uint32_t threadIdsEnd(unsigned possibleCores) {
    if (possibleCores >= END_MOST / END_PER_CORE) {
        return END_MOST;
    }
    uint32_t forCores = possibleCores * END_PER_CORE;
    return forCores > END_DEFAULT ? forCores : END_DEFAULT;
}

static void freeNodes(struct ThreadIds *ids, struct IdNodes *nodes) {
    for (struct IdNode *node = idNodesPop(nodes); node != nullptr; node = idNodesPop(nodes)) {
        ids->freeNode(node);
    }
}

// Linux's idr_alloc_cyclic as alloc_pid calls it, the lock held: from where the last search ended, then once more from
// the lowest allowed.
static int takeNext(struct ThreadIds *ids, struct IdNodes *spares, uint32_t *id) {
    uint32_t lowest = ids->next > THREAD_IDS_RESERVED ? THREAD_IDS_RESERVED : 1;
    uint32_t from = ids->next > lowest ? ids->next : lowest;
    int error = idTreeTake(&ids->tree, spares, nullptr, from, ids->end - 1, id);
    if (error == -ENOSPC && from > lowest) {
        error = idTreeTake(&ids->tree, spares, nullptr, lowest, ids->end - 1, id);
    }
    if (error == 0) {
        ids->next = *id + 1;
    }
    return error;
}

// A node the tree lacks is allocated with the lock let go, where memory can be reclaimed (Linux's idr_preload), then
// the search made again: most takes need none, one in 64 one.
int threadIdTake(struct ThreadIds *ids, uint32_t *id) {
    struct IdNodes spares = {};
    int error;
    for (;;) {
        uint64_t flags = spinLockIrqSave(&ids->lock);
        error = takeNext(ids, &spares, id);
        spinUnlockIrqRestore(&ids->lock, flags);
        if (error != -ENOMEM) {
            break;
        }
        struct IdNode *node = ids->allocateNode();
        if (node == nullptr) {
            break;
        }
        idNodesPush(&spares, node);
    }
    // Another core's take may have added the nodes this one was to.
    freeNodes(ids, &spares);
    return error == -ENOSPC ? -EAGAIN : error;
}

void threadIdPublish(struct ThreadIds *ids, struct Thread *thread) {
    uint64_t flags = spinLockIrqSave(&ids->lock);
    idTreeSet(&ids->tree, thread->id, thread);
    spinUnlockIrqRestore(&ids->lock, flags);
}

struct Thread *threadIdFind(struct ThreadIds *ids, uint32_t id) {
    uint64_t flags = spinLockIrqSave(&ids->lock);
    struct Thread *thread = idTreeFind(&ids->tree, id);
    if (thread != nullptr) {
        threadGet(thread);
    }
    spinUnlockIrqRestore(&ids->lock, flags);
    return thread;
}

void threadIdRelease(struct ThreadIds *ids, uint32_t id) {
    struct IdNodes freed = {};
    uint64_t flags = spinLockIrqSave(&ids->lock);
    idTreeRelease(&ids->tree, &freed, id);
    spinUnlockIrqRestore(&ids->lock, flags);
    freeNodes(ids, &freed);
}
