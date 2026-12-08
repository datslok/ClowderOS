// A static Linux program pointing FS and GS at its own data, as a libc does for thread-local variables, built by Clang
// without a libc (the Makefile's programs; tests/programs/start.S): by arch_prctl(2), its answers checked against
// Linux's, then by wrfsbase and wrgsbase where AT_HWCAP2 says the kernel allows them. A failed check ends it by
// exit_group with the check's number; once all passed it says so, and whether it was allowed, and ends with 0.
#include "syscalls.h"

#include <stdint.h>

// Linux's values (arch/x86/include/uapi/asm/prctl.h, hwcap2.h, include/uapi/linux/auxvec.h).
static constexpr uint64_t ARCH_SET_GS = 0x1001;
static constexpr uint64_t ARCH_SET_FS = 0x1002;
static constexpr uint64_t ARCH_GET_FS = 0x1003;
static constexpr uint64_t ARCH_GET_GS = 0x1004;
static constexpr uint64_t AT_HWCAP2 = 26;
static constexpr uint64_t HWCAP2_FSGSBASE = 1u << 1;
static constexpr uint32_t USER_DS = 0x2b;
static constexpr long EPERM = 1;
static constexpr long EFAULT = 14;
static constexpr long EINVAL = 22;

static constexpr uint64_t USER_END = 0x7ffffffff000;
static constexpr uint64_t UNMAPPED = 0x10000;
static constexpr uint64_t KERNEL = 0xffff800000000000;

static const char PASSED_ON[] = "arch_prctl_check: FS and GS as Linux's, FSGSBASE on\n";
static const char PASSED_OFF[] = "arch_prctl_check: FS and GS as Linux's, FSGSBASE off\n";

// What FS and GS are pointed at.
static volatile uint64_t fsData = 0x1234;
static volatile uint64_t gsData = 0x5678;
// A page of bss never touched before the kernel writes a get's answer there.
static alignas(4096) volatile uint64_t untouched[512];

static long archPrctl(uint64_t option, uint64_t argument) {
    return linuxCall3(SYS_arch_prctl, option, argument, 0);
}

static uint64_t address(const volatile void *data) {
    return (uint64_t)(uintptr_t)data;
}

static uint64_t getBase(uint64_t option) {
    uint64_t base = UINT64_MAX;
    return archPrctl(option, address(&base)) == 0 ? base : UINT64_MAX;
}

static uint64_t throughFs(void) {
    uint64_t value;
    __asm__ volatile("movq %%fs:0, %0" : "=r"(value) : : "memory");
    return value;
}

static uint64_t throughGs(void) {
    uint64_t value;
    __asm__ volatile("movq %%gs:0, %0" : "=r"(value) : : "memory");
    return value;
}

static uint32_t selectors(void) {
    uint32_t fs;
    uint32_t gs;
    __asm__ volatile("movl %%fs, %0\n\t" "movl %%gs, %1" : "=r"(fs), "=r"(gs));
    return fs | gs;
}

// Both selectors the user's data first, so each set is seen to make its own 0, as Linux's.
static int checkSet(void) {
    if (getBase(ARCH_GET_FS) != 0 || getBase(ARCH_GET_GS) != 0) {
        return 1;
    }
    __asm__ volatile("movl %0, %%fs\n\t" "movl %0, %%gs" : : "r"(USER_DS));
    if (archPrctl(ARCH_SET_FS, address(&fsData)) != 0 || throughFs() != fsData) {
        return 2;
    }
    if (archPrctl(ARCH_SET_GS, address(&gsData)) != 0 || throughGs() != gsData) {
        return 3;
    }
    if (selectors() != 0) {
        return 12;
    }
    return getBase(ARCH_GET_FS) != address(&fsData) || getBase(ARCH_GET_GS) != address(&gsData) ? 4 : 0;
}

// Each refusal leaves the bases as they were.
static int checkRefused(void) {
    if (archPrctl(ARCH_SET_FS, USER_END) != -EPERM || archPrctl(ARCH_SET_GS, KERNEL) != -EPERM) {
        return 5;
    }
    if (archPrctl(ARCH_GET_FS, KERNEL) != -EFAULT || archPrctl(ARCH_GET_GS, UNMAPPED) != -EFAULT) {
        return 6;
    }
    if (archPrctl(0x1005, 0) != -EINVAL) {
        return 7;
    }
    if (archPrctl(ARCH_GET_FS, address(&untouched[7])) != 0 || untouched[7] != address(&fsData)) {
        return 8;
    }
    return throughFs() != fsData || throughGs() != gsData ? 9 : 0;
}

// The two traded by the program itself; the kernel's answers follow.
static int checkInstructions(void) {
    __asm__ volatile("wrfsbase %0" : : "r"(address(&gsData)));
    __asm__ volatile("wrgsbase %0" : : "r"(address(&fsData)));
    if (throughFs() != gsData || throughGs() != fsData) {
        return 10;
    }
    return getBase(ARCH_GET_FS) != address(&gsData) || getBase(ARCH_GET_GS) != address(&fsData) ? 11 : 0;
}

// AT_HWCAP2 from the stack's auxiliary vector, after the arguments' and the environment's null pointers.
static uint64_t hardwareCaps2(const uint64_t *stack) {
    const uint64_t *entry = stack + 1 + stack[0] + 1;
    while (*entry != 0) {
        entry++;
    }
    for (entry++; entry[0] != 0; entry += 2) {
        if (entry[0] == AT_HWCAP2) {
            return entry[1];
        }
    }
    return 0;
}

int programCheck(uint64_t *stack, uint64_t registers, uint64_t flags) {
    (void)registers;
    (void)flags;
    bool allowed = (hardwareCaps2(stack) & HWCAP2_FSGSBASE) != 0;
    int failed = checkSet();
    if (failed == 0) {
        failed = checkRefused();
    }
    if (failed == 0 && allowed) {
        failed = checkInstructions();
    }
    if (failed != 0) {
        return failed;
    }
    if (allowed) {
        linuxWrite(1, address(PASSED_ON), sizeof PASSED_ON - 1);
    } else {
        linuxWrite(1, address(PASSED_OFF), sizeof PASSED_OFF - 1);
    }
    return 0;
}
