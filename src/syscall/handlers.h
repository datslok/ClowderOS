// The handlers syscall/table.c registers, one a Linux call, named as Linux's sys_<name> in our case
// (syscall/syscall.h's SyscallHandler).
#pragma once

#include "syscall/syscall.h"

int64_t sysWrite(struct InterruptFrame *frame);
int64_t sysWritev(struct InterruptFrame *frame);
int64_t sysGetcpu(struct InterruptFrame *frame);
int64_t sysGetrandom(struct InterruptFrame *frame);
int64_t sysSetRobustList(struct InterruptFrame *frame);
int64_t sysRseq(struct InterruptFrame *frame);
int64_t sysGettimeofday(struct InterruptFrame *frame);
int64_t sysTime(struct InterruptFrame *frame);
int64_t sysGetrusage(struct InterruptFrame *frame);
int64_t sysTimes(struct InterruptFrame *frame);
int64_t sysClockGettime(struct InterruptFrame *frame);
int64_t sysClockGetres(struct InterruptFrame *frame);
int64_t sysGetpid(struct InterruptFrame *frame);
int64_t sysGettid(struct InterruptFrame *frame);
int64_t sysGetppid(struct InterruptFrame *frame);
int64_t sysSetTidAddress(struct InterruptFrame *frame);
int64_t sysPrlimit64(struct InterruptFrame *frame);
int64_t sysGetrlimit(struct InterruptFrame *frame);
int64_t sysSetrlimit(struct InterruptFrame *frame);
int64_t sysMmap(struct InterruptFrame *frame);
int64_t sysMprotect(struct InterruptFrame *frame);
int64_t sysMunmap(struct InterruptFrame *frame);
int64_t sysMremap(struct InterruptFrame *frame);
int64_t sysMadvise(struct InterruptFrame *frame);
int64_t sysMlock(struct InterruptFrame *frame);
int64_t sysMlock2(struct InterruptFrame *frame);
int64_t sysMunlock(struct InterruptFrame *frame);
int64_t sysMlockall(struct InterruptFrame *frame);
int64_t sysMunlockall(struct InterruptFrame *frame);
int64_t sysBrk(struct InterruptFrame *frame);
int64_t sysPrctl(struct InterruptFrame *frame);
int64_t sysArchPrctl(struct InterruptFrame *frame);
[[noreturn]] int64_t sysExit(struct InterruptFrame *frame);
[[noreturn]] int64_t sysExitGroup(struct InterruptFrame *frame);
int64_t sysSchedYield(struct InterruptFrame *frame);
