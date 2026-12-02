// Linux's qspinlock's slow path (kernel/locking/qspinlock.c's behaviour, docs/research/SMP.md): the second waiter
// spins on the lock word with the pending bit set; later ones queue, each spinning on its own node until handed the
// lock, so a release touches one other core's cache line.
#include "arch/spinlock.h"

#include "arch/cpu.h"

static unsigned bootCore(void) {
    return 0;
}

static struct SpinNodes bootNodes;
static struct SpinCores cores = {.nodes = &bootNodes, .count = 1, .thisCore = bootCore};

void spinLockUseCores(const struct SpinCores *use) {
    if (use->count == 0 || use->count > SPIN_MOST_CORES) {
        cpuHaltForever();
    }
    cores = *use;
}

// How long a waiter that finds the lock passing from its owner to the pending waiter waits for that to end before it
// queues: Linux's _Q_PENDING_LOOPS on x86.
static constexpr unsigned PENDING_SPINS = 1u << 9;

static uint32_t encodeTail(unsigned core, unsigned index) {
    return (core + 1) << SPIN_TAIL_CORE_SHIFT | index << SPIN_TAIL_SHIFT;
}

static struct SpinNode *decodeTail(uint32_t tail) {
    unsigned core = (tail >> SPIN_TAIL_CORE_SHIFT) - 1;
    unsigned index = tail >> SPIN_TAIL_SHIFT & (SPIN_NODES - 1);
    return &cores.nodes[core].node[index];
}

static uint32_t loadValue(struct SpinLock *lock, int order) {
    return __atomic_load_n(&lock->value, order);
}

// Sets pending and returns the word as it was. Only the bit's old state is used from the atomic, so the compiler can
// emit lock bts, as Linux's x86 form, instead of a compare-exchange loop.
static uint32_t fetchSetPending(struct SpinLock *lock) {
    uint32_t wasPending = __atomic_fetch_or(&lock->value, SPIN_PENDING, __ATOMIC_ACQUIRE) & SPIN_PENDING;
    return wasPending | (loadValue(lock, __ATOMIC_RELAXED) & ~SPIN_PENDING);
}

// The pending waiter's path: wait for the owner to leave, then take the lock and clear pending in one 16-bit store.
static void takeAsPending(struct SpinLock *lock, uint32_t value) {
    while ((value & SPIN_LOCKED_MASK) != 0) {
        cpuRelax();
        value = loadValue(lock, __ATOMIC_ACQUIRE);
    }
    __atomic_store_n(&lock->lockedPending, (uint16_t)SPIN_LOCKED, __ATOMIC_RELAXED);
}

static void queue(struct SpinLock *lock) {
    unsigned core = cores.thisCore();
    struct SpinNode *first = &cores.nodes[core].node[0];
    unsigned index = (unsigned)first->count++;
    // Nested past the four contexts (an NMI in an #MC in an interrupt in a task): no node left, so spin on the
    // trylock, as Linux does.
    if (index >= SPIN_NODES) {
        while (!spinTryLock(lock)) {
            cpuRelax();
        }
        first->count--;
        return;
    }
    // An interrupt arriving now must see the count taken before this node is reset.
    __atomic_signal_fence(__ATOMIC_SEQ_CST);
    struct SpinNode *node = &cores.nodes[core].node[index];
    node->locked = 0;
    node->next = nullptr;
    uint32_t tail = encodeTail(core, index);

    // The node's line may have been cold: the owner may have left meanwhile.
    if (spinTryLock(lock)) {
        first->count--;
        return;
    }
    // Release: the node's reset is seen by whoever reads the tail.
    uint32_t old = (uint32_t)__atomic_exchange_n(&lock->tail, (uint16_t)(tail >> SPIN_TAIL_SHIFT), __ATOMIC_ACQ_REL)
                   << SPIN_TAIL_SHIFT;
    struct SpinNode *next = nullptr;
    if (old != 0) {
        __atomic_store_n(&decodeTail(old)->next, node, __ATOMIC_RELAXED);
        while (__atomic_load_n(&node->locked, __ATOMIC_ACQUIRE) == 0) {
            cpuRelax();
        }
        next = __atomic_load_n(&node->next, __ATOMIC_RELAXED);
    }

    // At the head of the queue: wait for the owner and the pending waiter to leave.
    uint32_t value = loadValue(lock, __ATOMIC_ACQUIRE);
    while ((value & SPIN_LOCKED_PENDING_MASK) != 0) {
        cpuRelax();
        value = loadValue(lock, __ATOMIC_ACQUIRE);
    }
    // The last in the queue takes the lock and clears the tail in one compare-exchange.
    if ((value & ~SPIN_LOCKED_PENDING_MASK) == tail &&
        __atomic_compare_exchange_n(&lock->value, &value, SPIN_LOCKED, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
        first->count--;
        return;
    }
    // Someone queued behind: take the lock, wait for them to link in, and make them the head.
    __atomic_store_n(&lock->locked, (uint8_t)SPIN_LOCKED, __ATOMIC_RELAXED);
    while (next == nullptr) {
        cpuRelax();
        next = __atomic_load_n(&node->next, __ATOMIC_RELAXED);
    }
    __atomic_store_n(&next->locked, 1, __ATOMIC_RELEASE);
    first->count--;
}

void spinLockSlow(struct SpinLock *lock, uint32_t value) {
    // A hand-over from owner to pending waiter is in progress: let it finish, for a bounded time.
    if (value == SPIN_PENDING) {
        for (unsigned spins = 0; spins < PENDING_SPINS && value == SPIN_PENDING; spins++) {
            cpuRelax();
            value = loadValue(lock, __ATOMIC_RELAXED);
        }
    }
    // Anyone pending or queued already: queue behind them.
    if ((value & ~SPIN_LOCKED_MASK) != 0) {
        queue(lock);
        return;
    }
    value = fetchSetPending(lock);
    if ((value & ~SPIN_LOCKED_MASK) != 0) {
        // Someone else came first: undo pending if it was ours, and queue.
        if ((value & SPIN_PENDING) == 0) {
            __atomic_store_n(&lock->pending, 0, __ATOMIC_RELAXED);
        }
        queue(lock);
        return;
    }
    takeAsPending(lock, value);
}
