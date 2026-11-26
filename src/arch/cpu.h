// The processor's own instructions the kernel needs so far.
#pragma once

#include <stdint.h>

struct CpuidResult {
    uint32_t eax;
    uint32_t ebx;
    uint32_t ecx;
    uint32_t edx;
};

static inline struct CpuidResult cpuid(uint32_t leaf, uint32_t subleaf) {
    struct CpuidResult result;
    __asm__ volatile("cpuid"
                     : "=a"(result.eax), "=b"(result.ebx), "=c"(result.ecx), "=d"(result.edx)
                     : "a"(leaf), "c"(subleaf));
    return result;
}

// 1 GiB pages: CPUID 0x80000001, EDX bit 26 (Page1GB), on Zen 4 and most CPUs since 2010, not QEMU's default CPU.
static inline bool cpuHas1GPages(void) {
    if (cpuid(0x80000000, 0).eax < 0x80000001) {
        return false;
    }
    return (cpuid(0x80000001, 0).edx & (1u << 26)) != 0;
}

static inline void cpuInterruptsOff(void) {
    __asm__ volatile("cli" : : : "memory");
}

// Interrupts off, then halt: nothing wakes the core again.
[[noreturn]] static inline void cpuHaltForever(void) {
    for (;;) {
        __asm__ volatile("cli; hlt");
    }
}
