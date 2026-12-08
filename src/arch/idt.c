#include "arch/idt.h"

#include "arch/gdt.h"

#include <stddef.h>

static constexpr uint8_t GATE_INTERRUPT = 0x0e;
static constexpr uint8_t GATE_PRESENT = 0x80;
static constexpr unsigned GATE_PRIVILEGE_SHIFT = 5;

// The two vectors user code may raise by int n, as Linux's SYSG gates: int3 and into.
static constexpr unsigned VECTOR_BREAKPOINT = 3;
static constexpr unsigned VECTOR_OVERFLOW = 4;
static constexpr unsigned USER_PRIVILEGE = 3;

struct IdtGate idtGate(uintptr_t handler, unsigned ist, unsigned privilege) {
    return (struct IdtGate){
        .offsetLow = (uint16_t)handler,
        .selector = SELECTOR_KERNEL_CODE,
        .ist = (uint8_t)ist,
        .attributes = (uint8_t)(GATE_PRESENT | privilege << GATE_PRIVILEGE_SHIFT | GATE_INTERRUPT),
        .offsetMiddle = (uint16_t)(handler >> 16),
        .offsetHigh = (uint32_t)(handler >> 32),
    };
}

void idtFill(struct IdtGate idt[IDT_VECTORS], uintptr_t stubs) {
    for (unsigned vector = 0; vector < IDT_VECTORS; vector++) {
        bool user = vector == VECTOR_BREAKPOINT || vector == VECTOR_OVERFLOW;
        idt[vector] = idtGate(stubs + vector * INTERRUPT_STUB_SIZE, 0, user ? USER_PRIVILEGE : 0);
    }
}

void idtSetStack(struct IdtGate idt[IDT_VECTORS], unsigned vector, unsigned ist) {
    idt[vector].ist = (uint8_t)ist;
}

static void storeGate(struct IdtGate idt[IDT_VECTORS], unsigned vector, struct IdtGate gate) {
    uint64_t low;
    static_assert(offsetof(struct IdtGate, offsetHigh) == sizeof(low));
    __builtin_memcpy(&low, &gate, sizeof(low));
    __atomic_store_n((uint64_t *)&idt[vector], low, __ATOMIC_RELEASE);
}

void idtSetGate(struct IdtGate idt[IDT_VECTORS], unsigned vector, uintptr_t handler, unsigned ist) {
    storeGate(idt, vector, idtGate(handler, ist, 0));
}

void idtMoveGate(struct IdtGate idt[IDT_VECTORS], unsigned vector, uintptr_t handler) {
    struct IdtGate gate = idtGate(handler, idt[vector].ist, 0);
    gate.attributes = idt[vector].attributes;
    storeGate(idt, vector, gate);
}

void idtLoad(const struct IdtGate idt[IDT_VECTORS]) {
    struct TableRegister value = {.limit = IDT_VECTORS * sizeof(struct IdtGate) - 1, .base = (uintptr_t)idt};
    __asm__ volatile("lidt %0" : : "m"(value) : "memory");
}
