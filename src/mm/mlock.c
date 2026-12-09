#include "mm/mlock.h"

#include "arch/page.h"
#include "lib/errno.h"
#include "mm/mmap.h"

int mlockFlags(int flags, enum RegionFlags *lock) {
    if ((flags & ~MLOCK_ONFAULT) != 0) {
        return -EINVAL;
    }
    *lock = REGION_LOCKED | ((flags & MLOCK_ONFAULT) != 0 ? REGION_LOCK_ON_FAULT : 0);
    return 0;
}

// do_mlock's and sys_munlock's: the start down to its page, the length up from the byte it was, wrapping as Linux's
// PAGE_ALIGN does.
static void roundOut(uint64_t *start, uint64_t *length) {
    *length = pageUp(*length + *start % PAGE_SIZE);
    *start = pageDown(*start);
}

// mlock_fixup's skips: VM_SPECIAL (the vDSO's VM_DONTEXPAND) and VM_DROPPABLE are never locked.
static bool mayLock(const struct Region *region) {
    return (region->flags & (REGION_DONT_EXPAND | REGION_DROPPABLE)) == 0;
}

// mlock_fixup: [start, stop) of region given lock, unless it has it already or may not be locked.
static int lockPiece(struct AddressSpace *space, const struct Region *region, uint64_t start, uint64_t stop,
                     enum RegionFlags lock) {
    enum RegionFlags flags = (region->flags & ~REGION_LOCK_FLAGS) | lock;
    if (flags == region->flags || !mayLock(region)) {
        return 0;
    }
    return addressSpaceProtect(space, start, stop - start, flags);
}

// Looked up again each time, as a piece may have merged with the region before or after it.
int mlockChange(struct AddressSpace *space, uint64_t start, uint64_t length, enum RegionFlags lock) {
    roundOut(&start, &length);
    uint64_t end = start + length;
    if (end < start) {
        return -EINVAL;
    }
    while (start < end) {
        const struct Region *region = addressSpaceFindRegion(space, start);
        if (region == nullptr || region->start > start) {
            return -ENOMEM;
        }
        uint64_t stop = region->end < end ? region->end : end;
        int error = lockPiece(space, region, start, stop, lock);
        if (error != 0) {
            return error;
        }
        start = stop;
    }
    return 0;
}

int mlockAllFlags(int flags) {
    bool unknown = (flags & ~(MCL_CURRENT | MCL_FUTURE | MCL_ONFAULT)) != 0;
    return flags == 0 || unknown || flags == MCL_ONFAULT ? -EINVAL : 0;
}

// A region's lock is changed whole, so it is never cut, needing no record and never passing max_map_count; Linux
// ignores errors here all the same. A region that merged with the next is found again at the old end, already locked
// as asked, so passed over.
void mlockAll(struct AddressSpace *space, int flags) {
    enum RegionFlags lock = REGION_LOCKED | ((flags & MCL_ONFAULT) != 0 ? REGION_LOCK_ON_FAULT : 0);
    space->defaultFlags &= ~REGION_LOCK_FLAGS;
    if ((flags & MCL_FUTURE) != 0) {
        space->defaultFlags |= lock;
        if ((flags & MCL_CURRENT) == 0) {
            return;
        }
    }
    lock = (flags & MCL_CURRENT) != 0 ? lock : 0;
    const struct Region *region = addressSpaceFindRegion(space, 0);
    while (region != nullptr) {
        uint64_t end = region->end;
        (void)lockPiece(space, region, region->start, end, lock);
        region = addressSpaceFindRegion(space, end);
    }
}

int mlockPopulate(struct AddressSpace *space, uint64_t start, uint64_t length, uint64_t *faults) {
    roundOut(&start, &length);
    int error = mmapPopulateChecked(space, start, length, faults);
    if (error == -EFAULT) {
        return -ENOMEM;
    }
    return error == -ENOMEM ? -EAGAIN : error;
}
