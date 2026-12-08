// The futex calls, Linux v6.12's kernel/futex/syscalls.c: set_robust_list(2) so far.
#include "lib/errno.h"
#include "sched/thread.h"
#include "syscall/handlers.h"

// Linux's struct robust_list_head: three words, the only size it knows.
static constexpr uint64_t ROBUST_LIST_HEAD_SIZE = 24;

// The address is kept unread, as Linux's: a thread's exit walks the list once futexes exist (ROADMAP.md).
int64_t sysSetRobustList(struct InterruptFrame *frame) {
    if (syscallArgument(frame, 1) != ROBUST_LIST_HEAD_SIZE) {
        return -EINVAL;
    }
    currentThread()->robustList = syscallArgument(frame, 0);
    return 0;
}
