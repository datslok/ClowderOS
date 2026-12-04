// One timer for every core, when no core has a timer of its own (docs/research/TIMER_BROADCAST.md): each core's
// queue (time/timer.h) writes its earliest deadline into its slot, the shared hardware is armed for the earliest of
// all, and its interrupt wakes the due cores, its own directly, the others by VECTOR_LOCAL_TIMER, as FreeBSD's global
// event timer and Linux's one-shot broadcast. Pure: the hardware and the IPIs come through ops, so the tests use fakes.
// Cost: nothing at idle, nothing armed; one lock a deadline change; a walk over the cores an interrupt.
#pragma once

#include "arch/spinlock.h"

#include <stdint.h>

struct BroadcastOps {
    // The shared hardware armed for the clock's absolute time deadlineNs, replacing what it held; a past deadline
    // fires at once.
    void (*program)(void *context, uint64_t deadlineNs);
    void (*stop)(void *context);
    // VECTOR_LOCAL_TIMER sent to core, whose handler runs its queue as if its own timer had fired.
    void (*send)(void *context, unsigned core);
    void *context;
};

struct Broadcast {
    struct SpinLock lock;
    // One a core: its earliest deadline, or TIMER_DISARMED.
    uint64_t *deadlines;
    unsigned cores;
    // What the hardware holds, or TIMER_DISARMED.
    uint64_t armedNs;
    struct BroadcastOps ops;
};

// broadcast over deadlines (cores of them), all empty, nothing armed.
void broadcastInit(struct Broadcast *broadcast, uint64_t *deadlines, unsigned cores, struct BroadcastOps ops);

// Core's earliest deadline from now on, TIMER_DISARMED for none: the hardware re-armed only when it comes earlier
// than what it holds. A later or emptied deadline leaves it, as Linux's broadcast does: its interrupt then finds
// nothing due and arms the earliest left, one interrupt instead of a walk over the cores at each change. Any context.
void broadcastSet(struct Broadcast *broadcast, unsigned core, uint64_t deadlineNs);

// The hardware's interrupt on core self at nowNs, interrupts off: each due slot emptied, each due core but self sent
// VECTOR_LOCAL_TIMER, the earliest left armed or the hardware stopped (not again when a stray interrupt finds it
// stopped already). True when self is due: the caller then runs its
// own queue, after this has let go of the lock its queue's next deadline will take.
bool broadcastExpire(struct Broadcast *broadcast, unsigned self, uint64_t nowNs);
