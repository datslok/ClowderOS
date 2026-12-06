// The calls answered, one line each by Linux's number: a new call is its handler and its line here.
#include "syscall/handlers.h"

SyscallHandler *const syscallHandlers[SYSCALL_COUNT] = {
    [SYS_sched_yield] = sysSchedYield,
    [SYS_exit] = sysExit,
};
