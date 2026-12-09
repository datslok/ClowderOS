// brk(2): the calling thread's space under its mmap_lock, held for writing as Linux's sys_brk takes it; what it does
// is mm/brk.h's. Linux waits killably (mmap_write_lock_killable), which comes with signals.
#include "mm/brk.h"

#include "mm/mmap.h"
#include "sched/rwsem.h"
#include "sched/thread.h"
#include "syscall/handlers.h"

// Pages locked by mlockall's MCL_FUTURE are faulted in under the read lock, as Linux's mm_populate.
int64_t sysBrk(struct InterruptFrame *frame) {
    struct Thread *thread = currentThread();
    struct AddressSpace *space = thread->space;
    rwsemWriteLock(&space->mmapLock);
    uint64_t oldBrk = space->brk;
    uint64_t result = brkChange(space, syscallArgument(frame, 0));
    struct PopulateRange populate = brkPopulateRange(space, oldBrk);
    rwsemWriteUnlock(&space->mmapLock);
    if (populate.length != 0) {
        rwsemReadLock(&space->mmapLock);
        thread->minorFaults += mmapPopulate(space, populate.start, populate.length);
        rwsemReadUnlock(&space->mmapLock);
    }
    // At most MMAP_TASK_SIZE: positive as a result.
    return (int64_t)result;
}
