#include "irq/vectors.h"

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
