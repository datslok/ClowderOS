// mmap(2), mprotect(2), munmap(2), mremap(2), madvise(2), mlock(2), mlock2(2), munlock(2), mlockall(2) and
// munlockall(2): the calling thread's space under its mmap_lock, as Linux's vm_mmap_pgoff, do_mprotect_pkey,
// __vm_munmap, sys_mremap, do_madvise, do_mlock and sys_mlockall take it; what they do is mm/mmap.h's, mm/mprotect.h's,
// mm/mremap.h's, mm/madvise.h's and mm/mlock.h's.
#include "mm/mmap.h"

#include "mm/madvise.h"
#include "mm/mlock.h"
#include "mm/mprotect.h"
#include "mm/mremap.h"
#include "sched/rwsem.h"
#include "sched/thread.h"
#include "syscall/handlers.h"

// The populate runs after the write lock is let go, under the read lock, as Linux's mm_populate: faults elsewhere in
// the space go on meanwhile.
int64_t sysMmap(struct InterruptFrame *frame) {
    struct AddressSpace *space = currentThread()->space;
    const struct MmapRequest request = {
        .address = syscallArgument(frame, 0),
        .length = syscallArgument(frame, 1),
        .prot = syscallArgument(frame, 2),
        .flags = syscallArgument(frame, 3),
        .fd = syscallArgument(frame, 4),
        .offset = syscallArgument(frame, 5),
    };
    uint64_t populate = 0;
    rwsemWriteLock(&space->mmapLock);
    int64_t result = mmapMap(space, &request, &populate);
    rwsemWriteUnlock(&space->mmapLock);
    if (populate != 0) {
        rwsemReadLock(&space->mmapLock);
        currentThread()->minorFaults += mmapPopulate(space, (uint64_t)result, populate);
        rwsemReadUnlock(&space->mmapLock);
    }
    return result;
}

// A locked region made writable is populated under the write lock, as Linux's mprotect_fixup does.
int64_t sysMprotect(struct InterruptFrame *frame) {
    struct Thread *thread = currentThread();
    struct AddressSpace *space = thread->space;
    rwsemWriteLock(&space->mmapLock);
    int result = mprotectChange(space, syscallArgument(frame, 0), syscallArgument(frame, 1), syscallArgument(frame, 2),
                                &thread->minorFaults);
    rwsemWriteUnlock(&space->mmapLock);
    return result;
}

// do_mlock: the regions locked under the write lock, then their pages faulted in under the read lock.
static int64_t lockRange(struct InterruptFrame *frame, enum RegionFlags lock) {
    struct Thread *thread = currentThread();
    struct AddressSpace *space = thread->space;
    uint64_t start = syscallArgument(frame, 0);
    uint64_t length = syscallArgument(frame, 1);
    rwsemWriteLock(&space->mmapLock);
    int result = mlockChange(space, start, length, lock);
    rwsemWriteUnlock(&space->mmapLock);
    if (result != 0) {
        return result;
    }
    rwsemReadLock(&space->mmapLock);
    result = mlockPopulate(space, start, length, &thread->minorFaults);
    rwsemReadUnlock(&space->mmapLock);
    return result;
}

int64_t sysMlock(struct InterruptFrame *frame) {
    return lockRange(frame, REGION_LOCKED);
}

// The flags are an int in Linux: the register's upper half is ignored.
int64_t sysMlock2(struct InterruptFrame *frame) {
    enum RegionFlags lock = 0;
    int error = mlockFlags((int)syscallArgument(frame, 2), &lock);
    return error != 0 ? error : lockRange(frame, lock);
}

int64_t sysMunlock(struct InterruptFrame *frame) {
    struct AddressSpace *space = currentThread()->space;
    rwsemWriteLock(&space->mmapLock);
    int result = mlockChange(space, syscallArgument(frame, 0), syscallArgument(frame, 1), 0);
    rwsemWriteUnlock(&space->mmapLock);
    return result;
}

// sys_mlockall: the regions locked under the write lock, then for MCL_CURRENT the whole space faulted in under the
// read lock, its errors ignored (mm_populate). The flags are an int in Linux: the register's upper half is ignored.
int64_t sysMlockall(struct InterruptFrame *frame) {
    struct Thread *thread = currentThread();
    struct AddressSpace *space = thread->space;
    int flags = (int)syscallArgument(frame, 0);
    int error = mlockAllFlags(flags);
    if (error != 0) {
        return error;
    }
    rwsemWriteLock(&space->mmapLock);
    mlockAll(space, flags);
    rwsemWriteUnlock(&space->mmapLock);
    if ((flags & MCL_CURRENT) != 0) {
        rwsemReadLock(&space->mmapLock);
        thread->minorFaults += mmapPopulate(space, 0, MMAP_TASK_SIZE);
        rwsemReadUnlock(&space->mmapLock);
    }
    return 0;
}

int64_t sysMunlockall(struct InterruptFrame *) {
    struct AddressSpace *space = currentThread()->space;
    rwsemWriteLock(&space->mmapLock);
    mlockAll(space, 0);
    rwsemWriteUnlock(&space->mmapLock);
    return 0;
}

int64_t sysMunmap(struct InterruptFrame *frame) {
    struct AddressSpace *space = currentThread()->space;
    rwsemWriteLock(&space->mmapLock);
    int result = mmapUnmap(space, syscallArgument(frame, 0), syscallArgument(frame, 1));
    rwsemWriteUnlock(&space->mmapLock);
    return result;
}

// Linux's vdso_fix_landing: a program moving the vDSO by a syscall instruction inside it returns to where that now is.
static bool returnsIntoSpecial(const struct AddressSpace *space, uint64_t address, uint64_t rip) {
    const struct Region *region = addressSpaceFindRegion(space, address);
    return region != nullptr && region->special != nullptr && rip >= region->start && rip < region->end;
}

// Linux lets the lock go before freeing what a shrink unmapped; here it is held, as munmap's.
int64_t sysMremap(struct InterruptFrame *frame) {
    struct AddressSpace *space = currentThread()->space;
    const struct MremapRequest request = {
        .address = syscallArgument(frame, 0),
        .oldLength = syscallArgument(frame, 1),
        .newLength = syscallArgument(frame, 2),
        .flags = syscallArgument(frame, 3),
        .newAddress = syscallArgument(frame, 4),
    };
    struct PopulateRange populate = {};
    rwsemWriteLock(&space->mmapLock);
    bool landing = returnsIntoSpecial(space, request.address, frame->rip);
    int64_t result = mremapChange(space, &request, &populate);
    rwsemWriteUnlock(&space->mmapLock);
    if (landing && result >= 0) {
        frame->rip += (uint64_t)result - request.address;
    }
    if (populate.length != 0) {
        rwsemReadLock(&space->mmapLock);
        currentThread()->minorFaults += mmapPopulate(space, populate.start, populate.length);
        rwsemReadUnlock(&space->mmapLock);
    }
    return result;
}

// The advice is an int in Linux: the register's upper half is ignored.
int64_t sysMadvise(struct InterruptFrame *frame) {
    struct Thread *thread = currentThread();
    struct AddressSpace *space = thread->space;
    uint64_t start = syscallArgument(frame, 0);
    uint64_t length = syscallArgument(frame, 1);
    int advice = (int)syscallArgument(frame, 2);
    int result;
    if (madviseNeedsWriteLock(advice)) {
        rwsemWriteLock(&space->mmapLock);
        result = madviseRange(space, start, length, advice, &thread->minorFaults);
        rwsemWriteUnlock(&space->mmapLock);
    } else {
        rwsemReadLock(&space->mmapLock);
        result = madviseRange(space, start, length, advice, &thread->minorFaults);
        rwsemReadUnlock(&space->mmapLock);
    }
    return result;
}
