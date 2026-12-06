// A sleeping reader-writer lock's state, Linux's rw_semaphore (kernel/locking/rwsem.c, docs/research/FAULTS.md): here
// so a lower layer can hold one (mm/'s address spaces, Linux's mmap_lock); taken, waited on and woken by sched/rwsem.h,
// as sleeping needs threads. Readers share it, a writer holds it alone.
#pragma once

#include "arch/spinlock.h"
#include "lib/list.h"

#include <stdint.h>

// The count's bits, Linux's for 64 bits: a writer holds it; someone waits; the first waiter may no longer be barged
// past (handoff); then the readers holding it, in units of RWSEM_READER_BIAS; the top bit set only if they overflowed.
static constexpr uint64_t RWSEM_WRITER_LOCKED = 1ull << 0;
static constexpr uint64_t RWSEM_FLAG_WAITERS = 1ull << 1;
static constexpr uint64_t RWSEM_FLAG_HANDOFF = 1ull << 2;
static constexpr uint64_t RWSEM_FLAG_READ_FAIL = 1ull << 63;
static constexpr unsigned RWSEM_READER_SHIFT = 8;
static constexpr uint64_t RWSEM_READER_BIAS = 1ull << RWSEM_READER_SHIFT;
static constexpr uint64_t RWSEM_READER_MASK = ~(RWSEM_READER_BIAS - 1);
static constexpr uint64_t RWSEM_LOCK_MASK = RWSEM_WRITER_LOCKED | RWSEM_READER_MASK;
// A new reader queues when any is set: a writer holds it, or one waits, so readers cannot starve it.
static constexpr uint64_t RWSEM_READ_FAILED_MASK =
    RWSEM_WRITER_LOCKED | RWSEM_FLAG_WAITERS | RWSEM_FLAG_HANDOFF | RWSEM_FLAG_READ_FAIL;

struct Thread;

struct RwSemaphore {
    // The bits above, changed only atomically.
    uint64_t count;
    // The writer holding it, nullptr otherwise: Linux's owner without its reader hint, which only its writers'
    // spinning reads (ROADMAP.md).
    struct Thread *owner;
    // The waiters in the order they came, under waitLock (interrupts off).
    struct SpinLock waitLock;
    struct ListNode waiters;
};

static inline void rwsemInit(struct RwSemaphore *lock) {
    *lock = (struct RwSemaphore){};
    listInit(&lock->waiters);
}

// Lockless looks, as Linux's rwsem_is_locked and rwsem_is_contended: for checks, never to decide who holds it.
static inline bool rwsemIsLocked(const struct RwSemaphore *lock) {
    return (__atomic_load_n(&lock->count, __ATOMIC_RELAXED) & RWSEM_LOCK_MASK) != 0;
}

static inline bool rwsemWriteLocked(const struct RwSemaphore *lock) {
    return (__atomic_load_n(&lock->count, __ATOMIC_RELAXED) & RWSEM_WRITER_LOCKED) != 0;
}
