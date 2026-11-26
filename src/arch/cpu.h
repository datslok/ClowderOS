// The processor's own instructions the kernel needs so far.
#pragma once

static inline void cpuInterruptsOff(void) {
    __asm__ volatile("cli" : : : "memory");
}

// Interrupts off, then halt: nothing wakes the core again.
[[noreturn]] static inline void cpuHaltForever(void) {
    for (;;) {
        __asm__ volatile("cli; hlt");
    }
}
