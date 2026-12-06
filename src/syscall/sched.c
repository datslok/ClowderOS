// The scheduler's calls: Linux's kernel/exit.c and kernel/sched/syscalls.c, by its man pages exit(2) and
// sched_yield(2).
#include "syscall/handlers.h"

#include "sched/thread.h"

// exit(2): the calling thread ends with status's low 8 bits, which wait4 reports in bits 8-15 (Linux's do_exit of
// (error_code & 0xff) << 8). Never returns.
int64_t sysExit(struct InterruptFrame *frame) {
    int status = (int)syscallArgument(frame, 0);
    currentThread()->exitCode = (status & 0xff) << 8;
    threadExit();
}

// exit_group(2): every thread of the process ends with exit's code (Linux's do_group_exit). A program has one thread
// until clone(2) exists, so its group is itself: do_exit's path, as Linux takes for a lone thread.
int64_t sysExitGroup(struct InterruptFrame *frame) {
    sysExit(frame);
}

// sched_yield(2): always 0, the rest of the slice given up as Linux's do_sched_yield.
int64_t sysSchedYield(struct InterruptFrame *frame) {
    (void)frame;
    threadYield();
    return 0;
}
