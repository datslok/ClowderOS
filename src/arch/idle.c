#include "arch/idle.h"

#include "arch/sections.h"

extern const char cpuidleTextStart[];
extern const char cpuidleTextEnd[];

RO_AFTER_INIT bool cpuIdleClearsBuffers;

[[gnu::section(".cpuidle.text"), gnu::noinline]] void cpuWaitForInterrupt(void) {
    if (cpuIdleClearsBuffers) {
        __asm__ volatile("verw %0" : : "m"(verwSelector) : "cc");
    }
    __asm__ volatile("sti; hlt; cli" : : : "memory");
}

bool cpuInIdle(uintptr_t rip) {
    return rip >= (uintptr_t)cpuidleTextStart && rip < (uintptr_t)cpuidleTextEnd;
}
