#include "irq/exceptions.h"

#include "arch/idt.h"
#include "arch/page.h"
#include "log/panic.h"

static constexpr unsigned EXCEPTION_VECTORS = 32;

// Linux's words (do_error_trap's and die's strings); 7, 18, 20, 21 and 28-30 the SDM's and APM's, as the Linux files
// read hold no string for them.
static const char *const NAMES[EXCEPTION_VECTORS] = {
    [0] = "divide error",
    [1] = "debug",
    [2] = "NMI",
    [3] = "int3",
    [4] = "overflow",
    [5] = "bounds",
    [6] = "invalid opcode",
    [7] = "device not available",
    [8] = "double fault",
    [9] = "coprocessor segment overrun",
    [10] = "invalid TSS",
    [11] = "segment not present",
    [12] = "stack segment",
    [13] = "general protection fault",
    [14] = "page fault",
    [15] = "spurious",
    [16] = "fpu exception",
    [17] = "alignment check",
    [18] = "machine check",
    [19] = "simd exception",
    [20] = "virtualization exception",
    [21] = "control protection fault",
    [28] = "hypervisor injection",
    [29] = "VMM communication",
    [30] = "security exception",
};

const char *exceptionName(unsigned vector) {
    if (vector >= EXCEPTION_VECTORS) {
        return "unexpected interrupt";
    }
    return NAMES[vector] != nullptr ? NAMES[vector] : "reserved exception";
}

// One table for every core, a page of its own so it can be made read-only once filled.
static alignas(PAGE_SIZE) struct IdtGate idt[IDT_VECTORS];

void exceptionsStart(void) {
    idtFill(idt, (uintptr_t)interruptStubs);
    idtLoad(idt);
}

void interruptDispatch(struct InterruptFrame *frame) {
    panic("%s, vector %llu, error code %#llx, at %p", exceptionName((unsigned)frame->vector),
          (unsigned long long)frame->vector, (unsigned long long)frame->errorCode, (void *)frame->rip);
}
