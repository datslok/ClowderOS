#include "arch/idle.h"

extern const char cpuidleTextStart[];
extern const char cpuidleTextEnd[];

[[gnu::section(".cpuidle.text"), gnu::noinline]] void cpuWaitForInterrupt(void) {
    __asm__ volatile("sti; hlt; cli" : : : "memory");
}

bool cpuInIdle(uintptr_t rip) {
    return rip >= (uintptr_t)cpuidleTextStart && rip < (uintptr_t)cpuidleTextEnd;
}
