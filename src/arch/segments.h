// A user thread's segment registers (Linux v6.12's arch/x86/kernel/process_64.c): the selectors in DS, ES, FS and GS,
// and the bases of FS and GS, where programs keep thread-local data. The kernel reads memory through none of the
// user's: its own GS base is swapped in at each entry, so in the kernel the user's waits in IA32_KERNEL_GS_BASE.
#pragma once

#include <stdint.h>

// All zero for a new thread, as Linux's start_thread leaves them.
struct UserSegments {
    uint64_t fsBase;
    uint64_t gsBase;
    uint16_t ds;
    uint16_t es;
    uint16_t fs;
    uint16_t gs;
};

enum UserBase { USER_BASE_FS, USER_BASE_GS };

// Whether programs, and the kernel for them, move the bases by rdfsbase, wrfsbase and GS's pair (CR4's FSGSBASE): the
// boot core's choice, made once by segmentsStartBoot; until then, and without it, by MSR.
extern bool segmentsFsGsBase;

// The choice made, and the boot core's CR4 set for it: before the other cores wake, as the trampoline gives each the
// boot core's CR4 (arch/trampoline.h).
void segmentsStartBoot(bool fsGsBase);

// The running user thread's registers into segments, or the next one's from it. Interrupts off.
void segmentsSave(struct UserSegments *segments);
void segmentsLoad(const struct UserSegments *segments);

// The running thread's base; written, its selector becomes 0, as Linux's ARCH_SET_FS and ARCH_SET_GS. The value must
// be canonical.
uint64_t segmentsReadBase(enum UserBase base);
void segmentsWriteBase(enum UserBase base, uint64_t value);
