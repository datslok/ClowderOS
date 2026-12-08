// A static Linux program using rseq(2), built by Clang without a libc (the Makefile's programs;
// tests/programs/start.S), beside a kernel thread that keeps taking its core (init/user_tests.c): preempted inside a
// critical section it must start over, its core's number must come back after its page was dropped, and an unmapped
// area must end it by SIGSEGV. The exit code is the number of the first check that failed; without the kernel's part it
// spins for good.
#include "syscalls.h"

#include <stddef.h>
#include <stdint.h>

static constexpr long EPERM = 1;
static constexpr long EBUSY = 16;

static constexpr uint64_t PAGE = 4096;
static constexpr uint64_t MADV_DONTNEED = 4;
static constexpr uint64_t UNREGISTER = 1;
static constexpr uint32_t NO_CORE = UINT32_MAX;
// glibc's RSEQ_SIG on x86; the assembly below writes it before the abort address.
static constexpr uint64_t SIGNATURE = 0x53053053;

// Linux's struct rseq and struct rseq_cs.
struct Area {
    uint32_t coreStart;
    uint32_t core;
    uint64_t section;
    uint32_t flags;
    uint32_t node;
    uint32_t concurrencyId;
};
struct Section {
    uint64_t versionAndFlags;
    uint64_t start;
    uint64_t size;
    uint64_t abort;
};

static alignas(4096) volatile unsigned char page[PAGE];
static volatile struct Area *const area = (volatile struct Area *)page;
static struct Section section;

static const char PASSED[] = "rseq_check: started over when preempted, its core's number kept\n";

static long rseq(uint64_t size, uint64_t flags, uint64_t signature) {
    return linuxCall6(SYS_rseq, (uint64_t)(uintptr_t)page, size, flags, signature, 0, 0);
}

// The initial APIC ID, which is the core's number in QEMU.
static uint32_t coreByCpuid(void) {
    uint32_t eax = 1;
    uint32_t ebx;
    uint32_t ecx = 0;
    uint32_t edx;
    __asm__ volatile("cpuid" : "+a"(eax), "=b"(ebx), "+c"(ecx), "=d"(edx));
    return ebx >> 24;
}

// A critical section that never ends: only the kernel gets the thread out, to the abort address. The store naming the
// section is the last instruction before it, so an interrupt right after the store is already inside.
static void spinUntilSentOut(void) {
    __asm__ volatile(
        "leaq 1f(%%rip), %%rax\n\t" "movq %%rax, 8(%[section])\n\t" "leaq 2f(%%rip), %%rcx\n\t" "subq %%rax, %%rcx\n\t" "movq %%rcx, 16(%[section])\n\t" "leaq 3f(%%rip), %%rax\n\t" "movq %%rax, 24(%[section])\n\t" "movq %[section], 8(%[area])\n" "1:\n\t" "pause\n\t" "jmp 1b\n" "2:\n\t" ".long 0x53053053\n" "3:\n\t"
        :
        : [section] "r"(&section), [area] "r"(area)
        : "rax", "rcx", "cc", "memory");
}

// Registered with size: the core there at once, then a section left by its abort address and cleared.
static int checkSection(uint64_t size, uint32_t core) {
    if (rseq(size, 0, SIGNATURE) != 0) {
        return 1;
    }
    if (area->coreStart != core || area->core != core || area->node != 0 || area->concurrencyId != 0) {
        return 2;
    }
    spinUntilSentOut();
    return area->section != 0 || area->core != core ? 3 : 0;
}

// Preempted at least once by now, and it never slept.
static bool switchesCounted(void) {
    struct Rusage usage = {};
    return linuxCall3(SYS_getrusage, 0, (uint64_t)(uintptr_t)&usage, 0) == 0 && usage.involuntarySwitches > 0 &&
           usage.voluntarySwitches == 0;
}

int programCheck(uint64_t *stack, uint64_t registers, uint64_t flags) {
    (void)stack;
    (void)registers;
    (void)flags;
    uint32_t core = coreByCpuid();
    if (core == 0) {
        return 4;
    }
    int failed = checkSection(32, core);
    if (failed != 0) {
        return failed;
    }
    // The page gone: reads find zeros (the shared zero page) until the kernel, switching back to this thread, writes
    // the core again, which takes a page fault of its own.
    if (linuxCall3(SYS_madvise, (uint64_t)(uintptr_t)page, PAGE, MADV_DONTNEED) != 0) {
        return 5;
    }
    while (area->core != core) {
    }
    if (rseq(32, 0, SIGNATURE) != -EBUSY || rseq(32, UNREGISTER, 0) != -EPERM) {
        return 6;
    }
    if (rseq(32, UNREGISTER, SIGNATURE) != 0 || area->coreStart != 0 || area->core != NO_CORE) {
        return 7;
    }
    failed = checkSection(64, core);
    if (failed != 0) {
        return 10 + failed;
    }
    if (!switchesCounted()) {
        return 14;
    }
    if (linuxWrite(1, (uint64_t)(uintptr_t)PASSED, sizeof PASSED - 1) != sizeof PASSED - 1) {
        return 8;
    }
    if (linuxCall3(SYS_munmap, (uint64_t)(uintptr_t)page, PAGE, 0) != 0) {
        return 9;
    }
    for (;;) {
        __asm__ volatile("pause");
    }
}
