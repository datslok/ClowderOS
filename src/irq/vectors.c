#include "irq/vectors.h"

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

// A bit at a time: vectors are taken at boot and when a driver starts, never on a hot path.
int vectorTake(struct VectorMap *maps, size_t count) {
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

void vectorGive(struct VectorMap *maps, size_t count, unsigned vector) {
    for (size_t i = 0; i < count && vector < IDT_VECTORS; i++) {
        maps[i].words[vector / 32] &= ~(1u << (vector % 32));
    }
}

static InterruptHandler *handlers[IDT_VECTORS];
static InterruptHandler *unexpected;

void irqSetHandler(unsigned vector, InterruptHandler *handler) {
    if (vector < VECTOR_FIRST_EXTERNAL || vector >= IDT_VECTORS) {
        return;
    }
    handlers[vector] = handler;
}

void irqSetUnexpected(InterruptHandler *handler) {
    unexpected = handler;
}

bool irqDispatch(struct InterruptFrame *frame) {
    InterruptHandler *handler = frame->vector < IDT_VECTORS ? handlers[frame->vector] : nullptr;
    if (handler == nullptr) {
        handler = unexpected;
    }
    if (handler == nullptr) {
        return false;
    }
    handler(frame);
    return true;
}
