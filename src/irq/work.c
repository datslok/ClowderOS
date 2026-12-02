#include "irq/work.h"

#include "irq/apic.h"
#include "irq/vectors.h"

bool irqWorkPush(struct IrqWorkList *list, struct IrqWork *work) {
    if (__atomic_exchange_n(&work->queued, true, __ATOMIC_ACQUIRE)) {
        return false;
    }
    struct IrqWork *head = __atomic_load_n(&list->head, __ATOMIC_RELAXED);
    do {
        work->next = head;
    } while (!__atomic_compare_exchange_n(&list->head, &head, work, true, __ATOMIC_RELEASE, __ATOMIC_RELAXED));
    return head == nullptr;
}

// queued cleared before the run, so the run itself, or an NMI during it, may queue the work again.
void irqWorkRunList(struct IrqWorkList *list) {
    struct IrqWork *work = __atomic_exchange_n(&list->head, nullptr, __ATOMIC_ACQUIRE);
    while (work != nullptr) {
        struct IrqWork *next = work->next;
        __atomic_store_n(&work->queued, false, __ATOMIC_RELEASE);
        work->run(work);
        work = next;
    }
}

// The boot core's list until per-core data comes (the SMP step).
static struct IrqWorkList thisCore;
static bool started;

static void irqWorkInterrupt(struct InterruptFrame *) {
    apicEoi();
    irqWorkRunList(&thisCore);
}

void irqWorkQueue(struct IrqWork *work) {
    if (irqWorkPush(&thisCore, work) && __atomic_load_n(&started, __ATOMIC_RELAXED)) {
        apicSelfIpi(VECTOR_IRQ_WORK);
    }
}

void irqWorkStart(void) {
    irqSetHandler(VECTOR_IRQ_WORK, irqWorkInterrupt);
    __atomic_store_n(&started, true, __ATOMIC_RELAXED);
    if (__atomic_load_n(&thisCore.head, __ATOMIC_RELAXED) != nullptr) {
        apicSelfIpi(VECTOR_IRQ_WORK);
    }
}
