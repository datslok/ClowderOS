// Linux's x86-64 system calls for the boot tests' programs, which have no libc: the number in RAX, arguments in RDI,
// RSI, RDX, R10, R8, R9; syscall overwrites RCX and R11. A result from -4095 to -1 is a negated error code.
#pragma once

#include <stdint.h>

static constexpr long SYS_write = 1;
static constexpr long SYS_mmap = 9;
static constexpr long SYS_mprotect = 10;
static constexpr long SYS_munmap = 11;
static constexpr long SYS_brk = 12;
static constexpr long SYS_writev = 20;
static constexpr long SYS_mremap = 25;
static constexpr long SYS_madvise = 28;
static constexpr long SYS_getpid = 39;
static constexpr long SYS_gettimeofday = 96;
static constexpr long SYS_getrlimit = 97;
static constexpr long SYS_getrusage = 98;
static constexpr long SYS_times = 100;
static constexpr long SYS_getppid = 110;
static constexpr long SYS_arch_prctl = 158;
static constexpr long SYS_mlock = 149;
static constexpr long SYS_munlock = 150;
static constexpr long SYS_mlockall = 151;
static constexpr long SYS_munlockall = 152;
static constexpr long SYS_setrlimit = 160;
static constexpr long SYS_gettid = 186;
static constexpr long SYS_time = 201;
static constexpr long SYS_set_tid_address = 218;
static constexpr long SYS_clock_gettime = 228;
static constexpr long SYS_clock_getres = 229;
static constexpr long SYS_set_robust_list = 273;
static constexpr long SYS_prlimit64 = 302;
static constexpr long SYS_getcpu = 309;
static constexpr long SYS_getrandom = 318;
static constexpr long SYS_mlock2 = 325;
static constexpr long SYS_rseq = 334;

static inline long linuxCall3(long number, uint64_t first, uint64_t second, uint64_t third) {
    long result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"(number), "D"(first), "S"(second), "d"(third)
                     : "rcx", "r11", "memory");
    return result;
}

static inline long linuxCall6(long number, uint64_t first, uint64_t second, uint64_t third, uint64_t fourth,
                              uint64_t fifth, uint64_t sixth) {
    register uint64_t r10 __asm__("r10") = fourth;
    register uint64_t r8 __asm__("r8") = fifth;
    register uint64_t r9 __asm__("r9") = sixth;
    long result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"(number), "D"(first), "S"(second), "d"(third), "r"(r10), "r"(r8), "r"(r9)
                     : "rcx", "r11", "memory");
    return result;
}

// Linux's struct rusage, the words it never fills left unnamed.
struct Rusage {
    int64_t userSeconds;
    int64_t userMicroseconds;
    int64_t systemSeconds;
    int64_t systemMicroseconds;
    int64_t peakKib;
    int64_t unused[3];
    int64_t minorFaults;
    int64_t majorFaults;
    int64_t more[6];
    int64_t voluntarySwitches;
    int64_t involuntarySwitches;
};

static inline long linuxWrite(uint64_t fd, uint64_t buffer, uint64_t count) {
    return linuxCall3(SYS_write, fd, buffer, count);
}
