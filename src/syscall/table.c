// The calls answered, one line each by Linux's number: a new call is its handler and its line here.
#include "syscall/handlers.h"

// clang-format off: it would set them in columns.
SyscallHandler *const syscallHandlers[SYSCALL_COUNT] = {
    [SYS_write] = sysWrite,
    [SYS_mmap] = sysMmap,
    [SYS_mprotect] = sysMprotect,
    [SYS_munmap] = sysMunmap,
    [SYS_brk] = sysBrk,
    [SYS_writev] = sysWritev,
    [SYS_sched_yield] = sysSchedYield,
    [SYS_mremap] = sysMremap,
    [SYS_madvise] = sysMadvise,
    [SYS_getpid] = sysGetpid,
    [SYS_exit] = sysExit,
    [SYS_gettimeofday] = sysGettimeofday,
    [SYS_getrlimit] = sysGetrlimit,
    [SYS_getrusage] = sysGetrusage,
    [SYS_times] = sysTimes,
    [SYS_getppid] = sysGetppid,
    [SYS_prctl] = sysPrctl,
    [SYS_arch_prctl] = sysArchPrctl,
    [SYS_setrlimit] = sysSetrlimit,
    [SYS_gettid] = sysGettid,
    [SYS_time] = sysTime,
    [SYS_set_tid_address] = sysSetTidAddress,
    [SYS_clock_gettime] = sysClockGettime,
    [SYS_clock_getres] = sysClockGetres,
    [SYS_exit_group] = sysExitGroup,
    [SYS_set_robust_list] = sysSetRobustList,
    [SYS_prlimit64] = sysPrlimit64,
    [SYS_getcpu] = sysGetcpu,
    [SYS_getrandom] = sysGetrandom,
    [SYS_rseq] = sysRseq,
};
// clang-format on
