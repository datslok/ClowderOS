// Every thread's ID, Linux v6.12's kernel/pid.c (docs/research/PROCESSES.md): given out in order, so one is not used
// again until the numbers wrap, and looked up in the ID tree (lib/id_tree.h). Pure: nodes come through the table's
// hooks, called without its lock.
#pragma once

#include "arch/spinlock.h"
#include "lib/id_tree.h"
#include "sched/thread.h"

#include <stdint.h>

// Linux's RESERVED_PIDS: once past it, the numbers wrap to it, not to 1, leaving the boot's own processes theirs.
static constexpr uint32_t THREAD_IDS_RESERVED = 300;

struct ThreadIds {
    // Guards the tree and next, taken with interrupts off, as Linux's pidmap_lock.
    struct SpinLock lock;
    struct IdTree tree;
    // Where the next search starts, Linux's idr cursor; the first ID not given out, Linux's pid_max.
    uint32_t next;
    uint32_t end;
    // A zeroed struct IdNode, nullptr when memory runs out.
    void *(*allocateNode)(void);
    void (*freeNode)(struct IdNode *node);
};

// Linux's default pid_max: 32768, or 1024 a possible core if more, at most 4194304.
uint32_t threadIdsEnd(unsigned possibleCores);

// The next free ID, found by none until published. 0; -EAGAIN when all are taken; -ENOMEM.
int threadIdTake(struct ThreadIds *ids, uint32_t *id);

// The thread found by its ID from here on.
void threadIdPublish(struct ThreadIds *ids, struct Thread *thread);

// The thread published under id, held for the caller (threadPut); nullptr for none.
struct Thread *threadIdFind(struct ThreadIds *ids, uint32_t id);

// The ID free again: before its thread lets go of itself, so a thread found is always alive to be held.
void threadIdRelease(struct ThreadIds *ids, uint32_t id);
