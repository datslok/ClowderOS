// The test build's stand-in for the kernel's src/arch/interrupt_flag.h: a Windows program cannot run cli, so each
// thread (a core in the tests) keeps its interrupt flag in a variable, which tests read to check a lock turned
// interrupts off. Found first, as tests/fake/arch/io.h is (Makefile, TEST_CFLAGS).
#pragma once

#include <stdint.h>

// On, as a core runs with interrupts on; tests/fake_interrupt_flag.c.
extern thread_local bool fakeInterruptsOn;

static inline void cpuInterruptsOff(void) {
    fakeInterruptsOn = false;
}

static inline void cpuInterruptsOn(void) {
    fakeInterruptsOn = true;
}

static constexpr uint64_t CPU_FLAGS_INTERRUPTS = 1u << 9;

static inline uint64_t cpuInterruptsSave(void) {
    uint64_t flags = fakeInterruptsOn ? CPU_FLAGS_INTERRUPTS : 0;
    fakeInterruptsOn = false;
    return flags;
}

static inline void cpuInterruptsRestore(uint64_t flags) {
    if ((flags & CPU_FLAGS_INTERRUPTS) != 0) {
        fakeInterruptsOn = true;
    }
}

// No interrupt comes in the tests: the flag is left off, as the kernel's returns.
static inline void cpuWaitForInterrupt(void) {
    fakeInterruptsOn = false;
}
