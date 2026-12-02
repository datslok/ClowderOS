// The interrupt vectors past the exceptions (32-255): Linux's numbers (arch/x86/include/asm/irq_vectors.h), and the
// handler each vector runs. Linux's system vectors fill the top, devices start at 0x20 (docs/research/APIC.md).
#pragma once

#include "arch/idt.h"

#include <stdint.h>

enum : uint8_t {
    VECTOR_FIRST_EXTERNAL = 0x20,
    // The 8259s' lines once moved off the exceptions, Linux's ISA_IRQ_VECTOR(0) and (8).
    VECTOR_ISA_FIRST = 0x30,
    VECTOR_LOCAL_TIMER = 0xec,
    // A core's interrupt to itself, Linux's IRQ_WORK_VECTOR; the boot's first self-IPI uses it.
    VECTOR_IRQ_WORK = 0xf6,
    VECTOR_ERROR = 0xfe,
    // The APIC's spurious interrupt: its low four bits must be 1 on old CPUs, and it never takes an EOI.
    VECTOR_SPURIOUS = 0xff,
};

static_assert((VECTOR_SPURIOUS & 0x0f) == 0x0f);

typedef void InterruptHandler(struct InterruptFrame *frame);

// vector's handler from now on (32-255); nullptr takes it back.
void irqSetHandler(unsigned vector, InterruptHandler *handler);

// What a vector without a handler runs, once something can answer it (the APIC: irq/apic.h).
void irqSetUnexpected(InterruptHandler *handler);

// Runs frame's vector's handler, else the unexpected one: true; false when neither exists, so the caller reports
// the interrupt as a fault, as nothing should have raised it.
bool irqDispatch(struct InterruptFrame *frame);
