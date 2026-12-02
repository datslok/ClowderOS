// Linux's irq_work (kernel/irq_work.c): work queued from any context, an NMI or a machine check too, and run soon
// after from VECTOR_IRQ_WORK's interrupt on the same core, where the kernel's log may be written. A lock-free list a
// core, pushed by compare-exchange, so an NMI coming in the middle of a push pushes safely around it; a self-IPI
// raises the interrupt. Cost: nothing until something is queued, then one self-IPI for all that waits.
#pragma once

struct IrqWork {
    void (*run)(struct IrqWork *work);
    // Whatever run needs.
    void *context;
    struct IrqWork *next;
    bool queued;
};

struct IrqWorkList {
    struct IrqWork *head;
};

// Pushes work, unless it is queued already: true when the list was empty, so the caller raises the interrupt.
bool irqWorkPush(struct IrqWorkList *list, struct IrqWork *work);

// Takes every queued work and runs each once; a work may queue itself again as it runs.
void irqWorkRunList(struct IrqWorkList *list);

// Queues work on this core, raising the interrupt once irqWorkStart has run; before, it waits for it.
void irqWorkQueue(struct IrqWork *work);

// Once the boot core's APIC runs: VECTOR_IRQ_WORK's handler set, and what was queued before raised.
void irqWorkStart(void);
