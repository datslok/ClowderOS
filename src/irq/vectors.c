#include "irq/vectors.h"

#include "arch/spinlock.h"
#include "lib/errno.h"

static bool isFree(const struct VectorMap *maps, size_t count, unsigned vector) {
    if (vector == VECTOR_IA32_SYSCALL) {
        return false;
    }
    for (size_t i = 0; i < count; i++) {
        if ((maps[i].words[vector / 32] >> (vector % 32) & 1) != 0) {
            return false;
        }
    }
    return true;
}

// Every core's map under one lock, Linux's vector_lock: a level line's vector is looked for in every map at once.
static struct SpinLock vectorLock;

// The lowest device vector free in all count maps, marked in each: the vector, or -ENOSPC. Under the lock.
static int takeLocked(struct VectorMap *maps, size_t count) {
    for (unsigned vector = VECTOR_FIRST_EXTERNAL; vector < VECTOR_FIRST_SYSTEM; vector++) {
        if (isFree(maps, count, vector)) {
            for (size_t i = 0; i < count; i++) {
                maps[i].words[vector / 32] |= 1u << (vector % 32);
            }
            return (int)vector;
        }
    }
    return -ENOSPC;
}

// A bit at a time: vectors are taken at boot and when a driver starts, never on a hot path.
int vectorTake(struct VectorMap *maps, size_t count) {
    uint64_t flags = spinLockIrqSave(&vectorLock);
    int taken = takeLocked(maps, count);
    spinUnlockIrqRestore(&vectorLock, flags);
    return taken;
}

unsigned vectorFreeCount(const struct VectorMap *map) {
    unsigned freeCount = 0;
    for (unsigned vector = VECTOR_FIRST_EXTERNAL; vector < VECTOR_FIRST_SYSTEM; vector++) {
        freeCount += isFree(map, 1, vector);
    }
    return freeCount;
}

// A walk of every core's map: cores are counted in thousands at most, and a line is taken when a driver starts.
int vectorTakeSpread(struct VectorMap *maps, const bool eligible[], size_t count, bool level, size_t *core) {
    uint64_t flags = spinLockIrqSave(&vectorLock);
    int taken = -ENOSPC;
    size_t best = count;
    unsigned bestFree = 0;
    for (size_t index = 0; index < count; index++) {
        unsigned freeCount = __atomic_load_n(&eligible[index], __ATOMIC_ACQUIRE) ? vectorFreeCount(&maps[index]) : 0;
        if (freeCount > bestFree) {
            best = index;
            bestFree = freeCount;
        }
    }
    if (best < count) {
        taken = level ? takeLocked(maps, count) : takeLocked(&maps[best], 1);
        *core = best;
    }
    spinUnlockIrqRestore(&vectorLock, flags);
    return taken;
}

void vectorReserve(struct VectorMap *map, unsigned first, unsigned count) {
    uint64_t flags = spinLockIrqSave(&vectorLock);
    for (unsigned vector = first; vector < first + count && vector < IDT_VECTORS; vector++) {
        map->words[vector / 32] |= 1u << (vector % 32);
    }
    spinUnlockIrqRestore(&vectorLock, flags);
}

void vectorGive(struct VectorMap *maps, size_t count, unsigned vector) {
    uint64_t flags = spinLockIrqSave(&vectorLock);
    for (size_t i = 0; i < count && vector < IDT_VECTORS; i++) {
        maps[i].words[vector / 32] &= ~(1u << (vector % 32));
    }
    spinUnlockIrqRestore(&vectorLock, flags);
}

// Each a pointer, set by one core while others' interrupts read it: a release store and an acquire load are enough,
// so an interrupt never waits on a lock to find its handler.
static InterruptHandler *handlers[IDT_VECTORS];
static InterruptHandler *unexpected;

void irqSetHandler(unsigned vector, InterruptHandler *handler) {
    if (vector < VECTOR_FIRST_EXTERNAL || vector >= IDT_VECTORS) {
        return;
    }
    __atomic_store_n(&handlers[vector], handler, __ATOMIC_RELEASE);
}

void irqSetUnexpected(InterruptHandler *handler) {
    __atomic_store_n(&unexpected, handler, __ATOMIC_RELEASE);
}

// Set once at boot, before any line is taken; then read only.
static struct IrqCoreHandlers *coreHandlers;
static size_t coreHandlerCount;
static unsigned (*coreNumber)(void);

void irqUseCoreHandlers(struct IrqCoreHandlers *tables, size_t count, unsigned (*thisCore)(void)) {
    coreHandlers = tables;
    coreHandlerCount = count;
    coreNumber = thisCore;
}

static bool isDevice(uint64_t vector) {
    return vector >= VECTOR_FIRST_EXTERNAL && vector < VECTOR_FIRST_SYSTEM;
}

void irqSetCoreHandler(size_t core, unsigned vector, InterruptHandler *handler) {
    if (core >= coreHandlerCount || !isDevice(vector)) {
        return;
    }
    __atomic_store_n(&coreHandlers[core].handler[vector - VECTOR_FIRST_EXTERNAL], handler, __ATOMIC_RELEASE);
}

static InterruptHandler *handlerOf(uint64_t vector) {
    if (vector >= IDT_VECTORS) {
        return nullptr;
    }
    if (isDevice(vector) && coreHandlerCount != 0) {
        unsigned core = coreNumber();
        return core < coreHandlerCount
                   ? __atomic_load_n(&coreHandlers[core].handler[vector - VECTOR_FIRST_EXTERNAL], __ATOMIC_ACQUIRE)
                   : nullptr;
    }
    return __atomic_load_n(&handlers[vector], __ATOMIC_ACQUIRE);
}

bool irqDispatch(struct InterruptFrame *frame) {
    InterruptHandler *handler = handlerOf(frame->vector);
    if (handler == nullptr) {
        handler = __atomic_load_n(&unexpected, __ATOMIC_ACQUIRE);
    }
    if (handler == nullptr) {
        return false;
    }
    handler(frame);
    return true;
}
