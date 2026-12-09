#include "mm/mprotect.h"

#include "arch/page.h"
#include "lib/errno.h"
#include "mm/mmap.h"

// The limits' check when pages become data: refused only if they could have been added as they were, so RLIMIT_AS
// already reached does not refuse it.
static bool mayBecome(const struct AddressSpace *space, enum RegionFlags before, enum RegionFlags flags,
                      uint64_t pages) {
    return addressSpaceMayExpand(space, space->pageCounts, flags, pages) ||
           !addressSpaceMayExpand(space, space->pageCounts, before, pages);
}

// mprotect_fixup's populate: a locked private region made writable is written now, as its first write fault would
// break the zero page later.
static bool populatesWhenWritable(enum RegionFlags before, enum RegionFlags after) {
    return (before & (REGION_WRITE | REGION_SHARED | REGION_LOCKED)) == REGION_LOCKED && (after & REGION_WRITE) != 0;
}

// mprotect_fixup for [start, end) of region. A region made writable is charged unless it was before (VM_ACCOUNT); one
// made read-only before anything was written is no longer (Linux's test is a missing anon_vma).
static int protectPiece(struct AddressSpace *space, const struct Region *region, uint64_t start, uint64_t end,
                        enum RegionFlags access, uint64_t *faults) {
    enum RegionFlags flags = (region->flags & ~REGION_ACCESS) | access;
    if (flags == region->flags) {
        return 0;
    }
    if ((flags & REGION_WRITE) != 0) {
        if (!mayBecome(space, region->flags, flags, (end - start) / PAGE_SIZE)) {
            return -ENOMEM;
        }
        if ((region->flags & (REGION_ACCOUNT | REGION_WRITE | REGION_SHARED | REGION_NO_RESERVE)) == 0) {
            if (!mmapEnoughMemory(space, end - start)) {
                return -ENOMEM;
            }
            flags |= REGION_ACCOUNT;
        }
    } else if (!region->written) {
        flags &= ~REGION_ACCOUNT;
    }
    bool populates = populatesWhenWritable(region->flags, flags);
    int error = addressSpaceProtect(space, start, end - start, flags);
    if (error == 0 && populates) {
        // Its errors ignored, as populate_vma_page_range's are here.
        mmapPopulateChecked(space, start, end - start, faults);
    }
    return error;
}

// Looked up again each time, as a piece may have merged with the region before or after it. Linux's -EACCES also for
// rights a file was not opened with comes with files.
static int protectRange(struct AddressSpace *space, uint64_t start, uint64_t end, enum RegionFlags access,
                        uint64_t *faults) {
    while (start < end) {
        const struct Region *region = addressSpaceFindRegion(space, start);
        if (region == nullptr || region->start > start) {
            return -ENOMEM;
        }
        if (region->special != nullptr && (access & ~region->special->mayHave) != 0) {
            return -EACCES;
        }
        uint64_t stop = region->end < end ? region->end : end;
        int error = protectPiece(space, region, start, stop, access, faults);
        if (error != 0) {
            return error;
        }
        start = stop;
    }
    return 0;
}

int mprotectChange(struct AddressSpace *space, uint64_t start, uint64_t length, uint64_t prot, uint64_t *faults) {
    uint64_t grows = prot & (PROT_GROWSDOWN | PROT_GROWSUP);
    prot &= ~grows;
    if (grows == (PROT_GROWSDOWN | PROT_GROWSUP) || start % PAGE_SIZE != 0) {
        return -EINVAL;
    }
    if (length == 0) {
        return 0;
    }
    uint64_t end = start + pageUp(length);
    if (end <= start) {
        return -ENOMEM;
    }
    if ((prot & ~(PROT_READ | PROT_WRITE | PROT_EXEC | PROT_SEM)) != 0) {
        return -EINVAL;
    }
    const struct Region *first = addressSpaceFindRegion(space, start);
    if (first == nullptr || first->start >= end) {
        return -ENOMEM;
    }
    if (grows == PROT_GROWSDOWN) {
        if ((first->flags & REGION_GROWS_DOWN) == 0) {
            return -EINVAL;
        }
        start = first->start;
    } else if (first->start > start) {
        return -ENOMEM;
    } else if (grows == PROT_GROWSUP) {
        return -EINVAL;
    }
    return protectRange(space, start, end, mmapAccess(prot), faults);
}
