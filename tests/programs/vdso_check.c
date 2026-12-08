// A static Linux program using the vDSO, built by Clang without a libc (the Makefile's programs;
// tests/programs/start.S): found as a libc finds it, each clock between two system calls' answers, whether a system
// call was made; then its pages as Linux's special mappings. A failed check ends it by exit_group with the check's
// number; once all passed it says so and writes to the clock's page, and the kernel ends it by SIGSEGV. Run twice by
// the boot test: the second finds the library clean, though the first wrote to its copy.
#include "syscalls.h"
#include "vdso.h"

#include <stddef.h>
#include <stdint.h>

static constexpr uint64_t PAGE = 4096;
static constexpr int64_t SECOND = 1'000'000'000;
static constexpr long EACCES = 13;
static constexpr long EFAULT = 14;
static constexpr long EINVAL = 22;

// Linux's values (include/uapi/linux/mman.h and asm-generic's).
static constexpr uint64_t PROT_READ = 1;
static constexpr uint64_t PROT_WRITE = 2;
static constexpr uint64_t PROT_EXEC = 4;
static constexpr uint64_t MAP_PRIVATE_ANONYMOUS = 0x22;
static constexpr uint64_t MADV_DONTNEED = 4;
static constexpr uint64_t MREMAP_MOVE_FIXED = 3;

static constexpr uint64_t THREAD_CPU = 3;
static constexpr uint64_t REMOVED_CLOCK = 10;
// The first of the ELF header's spare bytes, 0 in the kernel's image.
static constexpr size_t SPARE_BYTE = 15;

struct Time {
    int64_t seconds;
    int64_t parts;
};

static const char BY_TSC[] = "vdso_check: the vDSO as Linux's, the time read without a system call\n";
static const char BY_CALL[] = "vdso_check: the vDSO as Linux's, the time by its system call\n";

// The library's first byte, its pages' size, and its functions as offsets, as it moves.
static uint64_t vdso;
static uint64_t vdsoSize;
static uint64_t gettime;
static uint64_t getres;
static uint64_t getTimeOfDay;
static uint64_t getSeconds;

// Where the last call's syscall instruction left RCX: inside the library when it made one, as syscall puts the return
// address there.
static uint64_t lastRcx;

// A call on a 16-aligned stack below the red zone, every register a C function may change named.
static int64_t callVdso(uint64_t offset, uint64_t first, const void *second) {
    uint64_t function = vdso + offset;
    uint64_t rcx = 0;
    __asm__ volatile("mov %%rsp, %%rbx; sub $128, %%rsp; and $-16, %%rsp; call *%%rax; mov %%rbx, %%rsp"
                     : "+a"(function), "+D"(first), "+S"(second), "+c"(rcx)
                     :
                     : "rbx", "rdx", "r8", "r9", "r10", "r11", "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6",
                       "xmm7", "xmm8", "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15", "memory", "cc");
    lastRcx = rcx;
    return (int64_t)function;
}

static bool madeSystemCall(void) {
    return lastRcx >= vdso && lastRcx < vdso + vdsoSize;
}

static uint64_t address(const void *data) {
    return (uint64_t)(uintptr_t)data;
}

static int64_t nanoseconds(struct Time time) {
    return time.parts < 0 || time.parts >= SECOND ? -1 : time.seconds * SECOND + time.parts;
}

static int64_t calledTime(uint64_t clock) {
    struct Time time = {.parts = -1};
    return linuxCall3(SYS_clock_gettime, clock, address(&time), 0) == 0 ? nanoseconds(time) : -1;
}

static int64_t vdsoTime(uint64_t clock) {
    struct Time time = {.parts = -1};
    return (int)callVdso(gettime, clock, &time) == 0 ? nanoseconds(time) : -1;
}

static uint64_t find(const char *name) {
    uint64_t function = vdsoFind(vdso, name);
    return function == 0 ? 0 : function - vdso;
}

// Both names of each function, the same code. No relocations (DT_RELA, DT_REL, DT_RELR): nobody would apply them.
static int checkLibrary(void) {
    const struct VdsoHeader *header = (const struct VdsoHeader *)vdso;
    if (vdso == 0 || vdso % PAGE != 0 || *(const uint32_t *)vdso != 0x464c457f || header->type != 3) {
        return 1;
    }
    const struct VdsoProgramHeader *load = (const struct VdsoProgramHeader *)(vdso + header->programHeaders);
    vdsoSize = (load->memorySize + PAGE - 1) & ~(PAGE - 1);
    if (load->type != 1 || load->flags != 5 || load->offset != 0 || load->address != 0) {
        return 2;
    }
    if (header->ident[SPARE_BYTE] != 0) {
        return 3;
    }
    gettime = find("__vdso_clock_gettime");
    getres = find("__vdso_clock_getres");
    getTimeOfDay = find("__vdso_gettimeofday");
    getSeconds = find("__vdso_time");
    if (gettime == 0 || getres == 0 || getTimeOfDay == 0 || getSeconds == 0 || find("clock_gettime") != gettime ||
        find("clock_getres") != getres || find("gettimeofday") != getTimeOfDay || find("time") != getSeconds) {
        return 4;
    }
    return vdsoDynamic(vdso, 7) != 0 || vdsoDynamic(vdso, 17) != 0 || vdsoDynamic(vdso, 36) != 0 ? 5 : 0;
}

// Each clock by the library, never behind the system call before it nor ahead of the one after.
static int checkClocks(void) {
    static const uint8_t CLOCKS[] = {0, 1, 4, 5, 6, 7, 11};
    for (unsigned round = 0; round < 100; round++) {
        for (size_t index = 0; index < sizeof CLOCKS; index++) {
            int64_t before = calledTime(CLOCKS[index]);
            int64_t between = vdsoTime(CLOCKS[index]);
            if (before <= 0 || between < before || between > calledTime(CLOCKS[index])) {
                return 6;
            }
        }
    }
    return 0;
}

static int checkOldCalls(void) {
    struct Time day = {.parts = -1};
    int32_t zone[2] = {-1, -1};
    int64_t seconds = 0;
    int64_t before = calledTime(0);
    if ((int)callVdso(getTimeOfDay, address(&day), zone) != 0 || zone[0] != 0 || zone[1] != 0 || day.parts < 0 ||
        day.parts >= 1'000'000) {
        return 7;
    }
    int64_t told = day.seconds * SECOND + day.parts * 1000;
    if (told < before - before % 1000 || told > calledTime(0) || (int)callVdso(getTimeOfDay, 0, nullptr) != 0) {
        return 8;
    }
    int64_t answer = callVdso(getSeconds, address(&seconds), nullptr);
    if (answer != seconds || answer < before / SECOND || answer > calledTime(0) / SECOND ||
        callVdso(getSeconds, 0, nullptr) < answer) {
        return 9;
    }
    return 0;
}

// What the library leaves to the system call, and the resolution, which it knows.
static int checkFallback(void) {
    struct Time time = {};
    int64_t before = calledTime(THREAD_CPU);
    int64_t between = vdsoTime(THREAD_CPU);
    if (!madeSystemCall() || between < before || between > calledTime(THREAD_CPU)) {
        return 10;
    }
    if ((int)callVdso(gettime, REMOVED_CLOCK, &time) != -EINVAL ||
        (int)callVdso(gettime, (uint32_t)-1, &time) != -EINVAL ||
        (int)callVdso(getres, REMOVED_CLOCK, &time) != -EINVAL) {
        return 11;
    }
    if ((int)callVdso(getres, 6, &time) != 0 || madeSystemCall() || time.seconds != 0 || time.parts != 1 ||
        (int)callVdso(getres, 1, nullptr) != 0) {
        return 12;
    }
    return 0;
}

// The clock's page never writable nor code, for the program or the kernel writing for it.
static int checkDataPage(void) {
    uint64_t data = vdso - PAGE;
    if (linuxCall3(SYS_mprotect, data, PAGE, PROT_READ | PROT_WRITE) != -EACCES ||
        linuxCall3(SYS_mprotect, data, PAGE, PROT_READ | PROT_EXEC) != -EACCES) {
        return 13;
    }
    return linuxCall3(SYS_clock_gettime, 1, data, 0) != -EFAULT || linuxCall3(SYS_clock_gettime, 1, vdso, 0) != -EFAULT
               ? 14
               : 0;
}

// The library written to: a copy of this program's, gone with MADV_DONTNEED; written again, for the next program to not
// find. Both mappings dropped come back.
static int checkCopy(void) {
    volatile unsigned char *spare = (volatile unsigned char *)(vdso + SPARE_BYTE);
    if (linuxCall3(SYS_mprotect, vdso, vdsoSize, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
        return 15;
    }
    *spare = 1;
    if (*spare != 1 || vdsoTime(1) <= 0) {
        return 16;
    }
    if (linuxCall3(SYS_madvise, vdso - PAGE, PAGE + vdsoSize, MADV_DONTNEED) != 0 || *spare != 0 || vdsoTime(1) <= 0) {
        return 17;
    }
    *spare = 1;
    return 0;
}

// The library's fallback, "syscall; ret", jumped into with a call of our own: 0 when there is none.
static uint64_t findSystemCall(void) {
    const unsigned char *bytes = (const unsigned char *)vdso;
    for (uint64_t at = 0; at + 3 <= vdsoSize; at++) {
        if (bytes[at] == 0x0f && bytes[at + 1] == 0x05 && bytes[at + 2] == 0xc3) {
            return vdso + at;
        }
    }
    return 0;
}

// Moved as CRIU moves it, the clock's page first; the library by its own syscall instruction, which returns to where it
// went (Linux's vdso_fix_landing).
static int checkMove(void) {
    long room = linuxCall6(SYS_mmap, 0, PAGE + vdsoSize, PROT_READ, MAP_PRIVATE_ANONYMOUS, (uint64_t)-1, 0);
    uint64_t systemCall = findSystemCall();
    if (room < 0 || systemCall == 0) {
        return 18;
    }
    uint64_t to = (uint64_t)room;
    if (linuxCall6(SYS_mremap, vdso - PAGE, PAGE, PAGE, MREMAP_MOVE_FIXED, to, 0) != room) {
        return 19;
    }
    register uint64_t r10 __asm__("r10") = MREMAP_MOVE_FIXED;
    register uint64_t r8 __asm__("r8") = to + PAGE;
    long result = SYS_mremap;
    __asm__ volatile("sub $128, %%rsp; call *%[call]; add $128, %%rsp"
                     : "+a"(result)
                     : [call] "b"(systemCall), "D"(vdso), "S"(vdsoSize), "d"(vdsoSize), "r"(r10), "r"(r8)
                     : "rcx", "r11", "memory", "cc");
    if (result != (long)(to + PAGE)) {
        return 20;
    }
    vdso = to + PAGE;
    return checkClocks() != 0 ? 21 : 0;
}

int programCheck(uint64_t *stack, uint64_t, uint64_t) {
    vdso = vdsoAddress(stack);
    int (*const checks[])(void) = {checkLibrary,  checkClocks, checkOldCalls, checkFallback,
                                   checkDataPage, checkCopy,   checkMove};
    for (size_t index = 0; index < sizeof checks / sizeof checks[0]; index++) {
        int failed = checks[index]();
        if (failed != 0) {
            return failed;
        }
    }
    vdsoTime(1);
    if (madeSystemCall()) {
        linuxWrite(1, address(BY_CALL), sizeof BY_CALL - 1);
    } else {
        linuxWrite(1, address(BY_TSC), sizeof BY_TSC - 1);
    }
    *(volatile uint64_t *)(vdso - PAGE) = 0;
    return 22;
}
