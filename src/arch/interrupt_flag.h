// RFLAGS' interrupt flag: turning interrupts off and on on this core. Its own header so the Windows tests, which cannot
// run cli, put a fake in its place (tests/fake/arch/interrupt_flag.h) and still test the code that takes locks.
#pragma once

#include <stdint.h>

static inline void cpuInterruptsOff(void) {
    __asm__ volatile("cli" : : : "memory");
}

static inline void cpuInterruptsOn(void) {
    __asm__ volatile("sti" : : : "memory");
}

// RFLAGS' interrupt flag.
static constexpr uint64_t CPU_FLAGS_INTERRUPTS = 1u << 9;

// Interrupts off; the flags before, for cpuInterruptsRestore.
static inline uint64_t cpuInterruptsSave(void) {
    uint64_t flags;
    __asm__ volatile("pushfq; pop %0; cli" : "=r"(flags) : : "memory");
    return flags;
}

static inline void cpuInterruptsRestore(uint64_t flags) {
    if ((flags & CPU_FLAGS_INTERRUPTS) != 0) {
        cpuInterruptsOn();
    }
}

// Whether interrupts are on on this core, Linux's !irqs_disabled(): off too in an interrupt handler, as the kernel's
// gates clear the flag.
static inline bool cpuInterruptsEnabled(void) {
    uint64_t flags;
    __asm__ volatile("pushfq; pop %0" : "=r"(flags) : : "memory");
    return (flags & CPU_FLAGS_INTERRUPTS) != 0;
}
