// Taking and letting go of a sleeping reader-writer lock (arch/rwsem.h), as Linux's rwsem (kernel/locking/rwsem.c
// v6.12, docs/research/FAULTS.md). Uncontended, each is one atomic instruction. A thread that cannot have it queues
// and sleeps, uninterruptibly until signals (ROADMAP.md). New readers queue behind a waiting writer, so a stream of
// readers cannot starve it; when a reader is first in line every queued reader is let in at once (up to
// RWSEM_READERS_WAKE_MOST a wake, Linux's phase-fair rule), writers one at a time in their order. The lock is granted
// before the sleeper is woken. A first waiter kept out longer than RWSEM_WAIT_TIMEOUT_NS sets the handoff bit, and
// from then on none can take it ahead of that waiter. Cost: O(1) a lock and unlock; a wake O(waiters woken), the
// first waiter's grant O(waiters) as Linux's. Called from threads, never interrupts; the wait sleeps, so with
// preemption on.
#pragma once

#include "arch/rwsem.h"

#include <stdint.h>

// Linux's RWSEM_WAIT_TIMEOUT: "at least 4ms" in the queue before the handoff.
static constexpr uint64_t RWSEM_WAIT_TIMEOUT_NS = 4'000'000;
// Linux's MAX_READERS_WAKEUP: the most readers one wake lets in, bounding the waker's work.
static constexpr unsigned RWSEM_READERS_WAKE_MOST = 0x100;

// Linux's down_read and down_write: until had.
void rwsemReadLock(struct RwSemaphore *lock);
void rwsemWriteLock(struct RwSemaphore *lock);

// Linux's down_read_trylock and down_write_trylock: had at once, or false with nothing changed; never sleep.
bool rwsemReadTryLock(struct RwSemaphore *lock);
bool rwsemWriteTryLock(struct RwSemaphore *lock);

// Linux's up_read and up_write: the waiters it now lets in woken.
void rwsemReadUnlock(struct RwSemaphore *lock);
void rwsemWriteUnlock(struct RwSemaphore *lock);

// Linux's downgrade_write: the writer holds it for reading from now on, never let go between, and the readers queued
// are let in with it.
void rwsemDowngrade(struct RwSemaphore *lock);
