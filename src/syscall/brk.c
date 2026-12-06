// brk(2): the calling thread's space under its mmap_lock, held for writing as Linux's sys_brk takes it; what it does
// is mm/brk.h's. Linux waits killably (mmap_write_lock_killable), which comes with signals.
#include "mm/brk.h"
#include "sched/rwsem.h"
#include "sched/thread.h"
#include "syscall/handlers.h"

int64_t sysBrk(struct InterruptFrame *frame) {
    struct AddressSpace *space = currentThread()->space;
    rwsemWriteLock(&space->mmapLock);
    uint64_t result = brkChange(space, syscallArgument(frame, 0));
    rwsemWriteUnlock(&space->mmapLock);
    // At most MMAP_TASK_SIZE: positive as a result.
    return (int64_t)result;
}
