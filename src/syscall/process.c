// The calls about a process's IDs, Linux v6.12's kernel/sys.c and kernel/fork.c: getpid(2), gettid(2), getppid(2),
// set_tid_address(2).
#include "proc/process.h"
#include "syscall/handlers.h"

int64_t sysGetpid(struct InterruptFrame *frame) {
    (void)frame;
    return currentThread()->process->id;
}

int64_t sysGettid(struct InterruptFrame *frame) {
    (void)frame;
    return currentThread()->id;
}

// The kernel started every program so far, so each answers 0, as Linux's init, whose parent is the idle task.
int64_t sysGetppid(struct InterruptFrame *frame) {
    (void)frame;
    return 0;
}

// The address is kept unread, as Linux's: the exit writes 0 there and wakes a futex when others use the space, which
// takes clone (ROADMAP.md).
int64_t sysSetTidAddress(struct InterruptFrame *frame) {
    struct Thread *thread = currentThread();
    thread->clearChildTid = syscallArgument(frame, 0);
    return thread->id;
}
