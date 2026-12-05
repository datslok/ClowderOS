// The test build's stand-in for the kernel's src/arch/interrupt_flag.h: a Windows program cannot run cli, so each
// thread (a core in the tests) keeps its interrupt flag in a variable, which tests read to check a lock turned
// interrupts off. Found first, as tests/fake/arch/io.h is (Makefile, TEST_CFLAGS).
#pragma once

#include <stdint.h>

// On, as a core runs with interrupts on; tests/fake_interrupt_flag.c. Reached through a call the compiler cannot see
// into, each use afresh: a thread_local's address may be kept across a call within a function, and a scheduler test's
// thread that sleeps on one Windows thread (a core) resumes on another, which would then write the first one's flag.
// The kernel's own reads go through GS each time.
[[gnu::noinline]] bool *fakeInterruptsOnHere(void);
#define fakeInterruptsOn (*fakeInterruptsOnHere())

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

static inline bool cpuInterruptsEnabled(void) {
    return fakeInterruptsOn;
}
