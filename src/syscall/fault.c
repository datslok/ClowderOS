// A page fault on user memory under its space's lock (syscall/fault.h).
#include "syscall/fault.h"

#include "sched/rwsem.h"
#include "sched/thread.h"

// Linux's upgrade_mmap_lock_carefully: the read lock let go, the write lock taken unless the fault may not wait.
static bool writeLockCarefully(struct RwSemaphore *lock, bool mayWait) {
    rwsemReadUnlock(lock);
    if (!mayWait) {
        return false;
    }
    rwsemWriteLock(lock);
    return true;
}

enum AddressSpaceFault faultUserMemory(struct AddressSpace *space, uint64_t address, uint64_t errorCode, bool mayWait) {
    struct RwSemaphore *lock = &space->mmapLock;
    if (!rwsemReadTryLock(lock)) {
        if (!mayWait) {
            return FAULT_MAP_ERROR;
        }
        rwsemReadLock(lock);
    }
    enum AddressSpaceFault result = addressSpaceFault(space, address, errorCode);
    if (result == FAULT_GROW_STACK) {
        if (!writeLockCarefully(lock, mayWait)) {
            return FAULT_MAP_ERROR;
        }
        if (!addressSpaceGrowStack(space, address)) {
            rwsemWriteUnlock(lock);
            return FAULT_MAP_ERROR;
        }
        rwsemDowngrade(lock);
        result = addressSpaceFault(space, address, errorCode);
    }
    rwsemReadUnlock(lock);
    currentThread()->minorFaults += result == FAULT_HANDLED;
    return result;
}
