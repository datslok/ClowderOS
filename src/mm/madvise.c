#include "mm/madvise.h"

#include "arch/page.h"
#include "arch/paging.h"
#include "lib/errno.h"

// madvise_behavior_valid.
static bool adviceIsKnown(int advice) {
    switch (advice) {
    case MADV_NORMAL:
    case MADV_RANDOM:
    case MADV_SEQUENTIAL:
    case MADV_WILLNEED:
    case MADV_DONTNEED:
    case MADV_FREE:
    case MADV_REMOVE:
    case MADV_DONTFORK:
    case MADV_DOFORK:
    case MADV_DONTDUMP:
    case MADV_DODUMP:
    case MADV_WIPEONFORK:
    case MADV_KEEPONFORK:
    case MADV_COLD:
    case MADV_PAGEOUT:
    case MADV_POPULATE_READ:
    case MADV_POPULATE_WRITE:
    case MADV_DONTNEED_LOCKED:
        return true;
    default:
        return false;
    }
}

bool madviseNeedsWriteLock(int advice) {
    switch (advice) {
    case MADV_WILLNEED:
    case MADV_DONTNEED:
    case MADV_DONTNEED_LOCKED:
    case MADV_FREE:
    case MADV_REMOVE:
    case MADV_COLD:
    case MADV_PAGEOUT:
    case MADV_POPULATE_READ:
    case MADV_POPULATE_WRITE:
        return false;
    default:
        return true;
    }
}

// madvise_vma_behavior's flag advice: 0 and the region's flags with it, or -EINVAL where its kind refuses it.
static int advisedFlags(enum RegionFlags flags, int advice, enum RegionFlags *advised) {
    bool droppable = (flags & REGION_DROPPABLE) != 0;
    switch (advice) {
    case MADV_NORMAL:
        *advised = flags & ~(REGION_RANDOM_READ | REGION_SEQUENTIAL_READ);
        return 0;
    case MADV_RANDOM:
        *advised = (flags & ~REGION_SEQUENTIAL_READ) | REGION_RANDOM_READ;
        return 0;
    case MADV_SEQUENTIAL:
        *advised = (flags & ~REGION_RANDOM_READ) | REGION_SEQUENTIAL_READ;
        return 0;
    case MADV_DONTFORK:
        *advised = flags | REGION_DONT_COPY;
        return 0;
    case MADV_DOFORK:
        *advised = flags & ~REGION_DONT_COPY;
        return 0;
    case MADV_WIPEONFORK:
        *advised = flags | REGION_WIPE_ON_FORK;
        return (flags & REGION_SHARED) != 0 ? -EINVAL : 0;
    case MADV_KEEPONFORK:
        *advised = flags & ~REGION_WIPE_ON_FORK;
        return droppable ? -EINVAL : 0;
    case MADV_DONTDUMP:
        *advised = flags | REGION_DONT_DUMP;
        return 0;
    case MADV_DODUMP:
        *advised = flags & ~REGION_DONT_DUMP;
        return droppable || (flags & REGION_DONT_EXPAND) != 0 ? -EINVAL : 0;
    default:
        return -EINVAL;
    }
}

// Advice a locked region refuses, as it would let its pages go: madvise_dontneed_free_valid_vma's, madvise_remove's
// and can_madv_lru_vma's. MADV_DONTNEED_LOCKED is the one way to drop them.
static bool dropsLockedPages(int advice) {
    return advice == MADV_DONTNEED || advice == MADV_FREE || advice == MADV_REMOVE || advice == MADV_COLD ||
           advice == MADV_PAGEOUT;
}

// madvise_vma_behavior for [start, end) of region. Linux holds shared memory's pages in a file, so MADV_DONTNEED only
// unmaps them; ours are in the page tables alone until fork brings real shared memory, so they stay mapped.
static int advisePiece(struct AddressSpace *space, const struct Region *region, uint64_t start, uint64_t end,
                       int advice) {
    bool shared = (region->flags & REGION_SHARED) != 0;
    if ((region->flags & REGION_LOCKED) != 0 && dropsLockedPages(advice)) {
        return -EINVAL;
    }
    switch (advice) {
    case MADV_WILLNEED:
    case MADV_COLD:
    case MADV_PAGEOUT:
        // About swap, which there is none of.
        return 0;
    case MADV_DONTNEED:
    case MADV_DONTNEED_LOCKED:
        return shared ? 0 : addressSpaceDropPages(space, start, end - start);
    case MADV_FREE:
        // Dropped at once, as madvise(2) allows; lazily, as Linux, once memory is reclaimed.
        return shared || region->special != nullptr ? -EINVAL : addressSpaceDropPages(space, start, end - start);
    case MADV_REMOVE:
        return shared ? addressSpaceDropPages(space, start, end - start) : -EINVAL;
    default:
        break;
    }
    enum RegionFlags flags = 0;
    int error = advisedFlags(region->flags, advice, &flags);
    if (error != 0 || flags == region->flags) {
        return error;
    }
    error = addressSpaceProtect(space, start, end - start, flags);
    return error == -ENOMEM ? -EAGAIN : error;
}

// madvise_walk_vmas. Looked up again each time, as a piece may have merged with the region before or after it.
static int adviseRegions(struct AddressSpace *space, uint64_t start, uint64_t end, int advice) {
    int holes = 0;
    while (start < end) {
        const struct Region *region = addressSpaceFindRegion(space, start);
        if (region == nullptr || region->start >= end) {
            return -ENOMEM;
        }
        if (region->start > start) {
            holes = -ENOMEM;
            start = region->start;
        }
        uint64_t stop = region->end < end ? region->end : end;
        int error = advisePiece(space, region, start, stop, advice);
        if (error != 0) {
            return error;
        }
        start = stop;
    }
    return holes;
}

// madvise_populate and check_vma_flags: unlike mmapPopulate the rights asked for are needed, and errors are told. A
// stack is not grown.
static int populate(struct AddressSpace *space, uint64_t start, uint64_t end, bool write, uint64_t *faults) {
    enum RegionFlags needed = write ? REGION_WRITE : REGION_READ;
    uint64_t code = PAGE_FAULT_USER | (write ? PAGE_FAULT_WRITE : 0);
    while (start < end) {
        const struct Region *region = addressSpaceFindRegion(space, start);
        if (region == nullptr || region->start > start) {
            return -ENOMEM;
        }
        if ((region->flags & needed) == 0) {
            return -EINVAL;
        }
        uint64_t stop = region->end < end ? region->end : end;
        for (; start < stop; start += PAGE_SIZE) {
            // The region allows the access, so only memory can be missing.
            if (addressSpaceFaultIn(space, start, code, faults) != FAULT_HANDLED) {
                return -ENOMEM;
            }
        }
    }
    return 0;
}

int madviseRange(struct AddressSpace *space, uint64_t start, uint64_t length, int advice, uint64_t *faults) {
    if (!adviceIsKnown(advice) || start % PAGE_SIZE != 0) {
        return -EINVAL;
    }
    if (length == 0) {
        return 0;
    }
    // A length page-aligned to 0 ends at start.
    uint64_t end = start + pageUp(length);
    if (end <= start) {
        return -EINVAL;
    }
    if (advice == MADV_POPULATE_READ || advice == MADV_POPULATE_WRITE) {
        return populate(space, start, end, advice == MADV_POPULATE_WRITE, faults);
    }
    return adviseRegions(space, start, end, advice);
}
