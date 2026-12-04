// Spinlocks, as Linux's qspinlock (docs/research/SMP.md): 4 bytes, one compare-exchange to take a free lock, and
// waiters past the second queue on their own core's cache line (Mellor-Crummey and Scott's MCS), so a release
// disturbs one waiter, not all of them.
#pragma once

#include "arch/cpu.h"
#include "arch/interrupt_flag.h"
#include "arch/preempt.h"

#include <stdint.h>

// The lock word, Linux's layout for fewer than 16K cores: the locked byte, the pending byte (its bit 0 used), then the
// tail, which names the last queued waiter as its core plus one (14 bits) and its node (2 bits). The halves and bytes
// are views of the one word, accessed atomically each at its own size, as Linux's are; x86 keeps mixed-size atomics
// coherent.
struct SpinLock {
    union {
        uint32_t value;
        struct {
            uint8_t locked;
            uint8_t pending;
        };
        struct {
            uint16_t lockedPending;
            uint16_t tail;
        };
    };
};

static constexpr uint32_t SPIN_LOCKED = 1;
static constexpr uint32_t SPIN_PENDING = 1u << 8;
static constexpr uint32_t SPIN_LOCKED_MASK = 0xff;
static constexpr uint32_t SPIN_LOCKED_PENDING_MASK = 0xffff;
static constexpr unsigned SPIN_TAIL_SHIFT = 16;
static constexpr unsigned SPIN_TAIL_CORE_SHIFT = 18;
// The tail's 14 bits hold the core plus one.
static constexpr unsigned SPIN_MOST_CORES = (1u << 14) - 1;

// A queued waiter: it spins on its own locked until its predecessor hands the lock over. One a context that can
// interrupt the one before (a task, a soft interrupt, an interrupt, an NMI), as Linux's qnodes; count, in a core's
// first node only, is how many are in use.
struct SpinNode {
    struct SpinNode *next;
    int32_t locked;
    int32_t count;
};

static constexpr unsigned SPIN_NODES = 4;

// A core's nodes, one 64-byte cache line.
struct SpinNodes {
    alignas(64) struct SpinNode node[SPIN_NODES];
};

// Where the queue finds each core's nodes and its own core's number. Until spinLockUseCores, one core: number 0 with
// nodes of its own. Only the slow path asks.
struct SpinCores {
    struct SpinNodes *nodes;
    unsigned count;
    unsigned (*thisCore)(void);
};

void spinLockUseCores(const struct SpinCores *cores);

// The waits: the lock seen taken by the first try.
void spinLockSlow(struct SpinLock *lock, uint32_t value);

// The word alone, Linux's queued_spin_trylock: for the slow path, whose caller already holds preemption off.
static inline bool spinTryAcquire(struct SpinLock *lock) {
    uint32_t value = __atomic_load_n(&lock->value, __ATOMIC_RELAXED);
    return value == 0 &&
           __atomic_compare_exchange_n(&lock->value, &value, SPIN_LOCKED, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}

// A held lock holds preemption off, as Linux's: a thread switched out holding one would stall every core spinning on
// it. A failed try leaves the count as it was.
static inline bool spinTryLock(struct SpinLock *lock) {
    preemptDisable();
    if (spinTryAcquire(lock)) {
        return true;
    }
    preemptEnable();
    return false;
}

// Inline, as Linux's: the uncontended lock is one compare-exchange and no call.
static inline void spinLock(struct SpinLock *lock) {
    preemptDisable();
    uint32_t value = 0;
    if (!__atomic_compare_exchange_n(&lock->value, &value, SPIN_LOCKED, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
        spinLockSlow(lock, value);
    }
}

// A plain byte store: x86 orders it after every access made under the lock, so no locked instruction is needed.
static inline void spinRelease(struct SpinLock *lock) {
    __atomic_store_n(&lock->locked, 0, __ATOMIC_RELEASE);
}

// A switch wanted while the lock was held happens here.
static inline void spinUnlock(struct SpinLock *lock) {
    spinRelease(lock);
    preemptEnable();
}

// For a lock an interrupt handler also takes: interrupts off first, or the handler would wait forever on the lock its
// own core holds. Returns the flags for spinUnlockIrqRestore.
static inline uint64_t spinLockIrqSave(struct SpinLock *lock) {
    uint64_t flags = cpuInterruptsSave();
    spinLock(lock);
    return flags;
}

// Linux's order: interrupts restored before preemption is enabled, so a switch wanted happens now, not at the next
// chance.
static inline void spinUnlockIrqRestore(struct SpinLock *lock, uint64_t flags) {
    spinRelease(lock);
    cpuInterruptsRestore(flags);
    preemptEnable();
}
