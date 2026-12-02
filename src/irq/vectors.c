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

// A bit at a time: vectors are taken at boot and when a driver starts, never on a hot path.
int vectorTake(struct VectorMap *maps, size_t count) {
    uint64_t flags = spinLockIrqSave(&vectorLock);
    int taken = -ENOSPC;
    for (unsigned vector = VECTOR_FIRST_EXTERNAL; vector < VECTOR_FIRST_SYSTEM; vector++) {
        if (isFree(maps, count, vector)) {
            for (size_t i = 0; i < count; i++) {
                maps[i].words[vector / 32] |= 1u << (vector % 32);
            }
            taken = (int)vector;
            break;
        }
    }
    spinUnlockIrqRestore(&vectorLock, flags);
    return taken;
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

bool irqDispatch(struct InterruptFrame *frame) {
    InterruptHandler *handler =
        frame->vector < IDT_VECTORS ? __atomic_load_n(&handlers[frame->vector], __ATOMIC_ACQUIRE) : nullptr;
    if (handler == nullptr) {
        handler = __atomic_load_n(&unexpected, __ATOMIC_ACQUIRE);
    }
    if (handler == nullptr) {
        return false;
    }
    handler(frame);
    return true;
}
