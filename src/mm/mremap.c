#include "mm/mremap.h"

#include "arch/paging.h"
#include "lib/errno.h"
#include "mm/mmap.h"

// vma_to_resize for the oldLength bytes at address in region, but for its limits: RLIMIT_AS and RLIMIT_DATA are the
// callers' (addressSpaceMayExpand), RLIMIT_MEMLOCK comes with mlock.
static int checkBlock(const struct Region *region, uint64_t address, uint64_t oldLength, uint64_t newLength,
                      uint64_t flags) {
    if (oldLength == 0 ||
        ((flags & MREMAP_DONTUNMAP) != 0 && (region->flags & (REGION_SHARED | REGION_DONT_EXPAND)) != 0)) {
        return -EINVAL;
    }
    bool grows = newLength != oldLength && (region->flags & REGION_DONT_EXPAND) != 0;
    return oldLength > region->end - address || grows ? -EFAULT : 0;
}

// move_vma's checks, then the move. With the old region kept, the whole new one is charged.
static int64_t moveBlock(struct AddressSpace *space, const struct Region *region, const struct RegionMove *move) {
    uint64_t kept = move->oldSize < move->newSize ? move->oldSize : move->newSize;
    uint64_t charged = move->keepOld ? move->newSize : move->newSize - kept;
    if (space->regionCount + 3 >= space->memory->maxMapCount ||
        ((region->flags & REGION_ACCOUNT) != 0 && !mmapEnoughMemory(space, charged))) {
        return -ENOMEM;
    }
    int error = addressSpaceMove(space, move);
    return error != 0 ? error : (int64_t)move->to;
}

// Room for newLength bytes as far into a 2 MiB table's reach as from, so whole tables move by one entry each: 2 MiB
// more searched for, as Linux's thp_get_unmapped_area, and the highest such address in it taken. Only for a block
// holding a whole table. Costs up to 2 MiB of addresses either side, no memory.
static bool findAlignedAddress(const struct AddressSpace *space, uint64_t from, uint64_t oldLength, uint64_t newLength,
                               uint64_t *address) {
    uint64_t intoTable = from % PAGE_SIZE_2M;
    uint64_t toNextTable = intoTable == 0 ? 0 : PAGE_SIZE_2M - intoTable;
    uint64_t gap = 0;
    if (oldLength < toNextTable + PAGE_SIZE_2M || newLength > MMAP_TASK_SIZE ||
        addressSpaceFindGap(space, newLength + PAGE_SIZE_2M, PAGE_SIZE, space->mmapBase, true, &gap) != 0) {
        return false;
    }
    uint64_t highest = gap + PAGE_SIZE_2M;
    *address = highest - (highest - from) % PAGE_SIZE_2M;
    return true;
}

static int findAddress(const struct AddressSpace *space, const struct RegionMove *move, uint64_t hint,
                       uint64_t *address) {
    if (hint == 0 && findAlignedAddress(space, move->from, move->oldSize, move->newSize, address)) {
        return 0;
    }
    return mmapPickAddress(space, hint, move->newSize, 0, address);
}

static void leaveOut(const struct AddressSpace *space, struct PageCounts *counts, uint64_t start, uint64_t size) {
    struct PageCounts range = addressSpaceCountRange(space, start, start + size);
    counts->mapped -= range.mapped;
    counts->data -= range.data;
}

// mremap_to's limits: a longer block, or a second one (MREMAP_DONTUNMAP), counted after what MREMAP_FIXED replaces is
// gone, as Linux unmaps that first.
static bool mayMoveTo(const struct AddressSpace *space, const struct Region *region, const struct RegionMove *move,
                      uint64_t flags) {
    uint64_t kept = move->keepOld ? 0 : move->oldSize;
    if (move->newSize <= kept) {
        return true;
    }
    struct PageCounts counts = space->pageCounts;
    if ((flags & MREMAP_FIXED) != 0) {
        leaveOut(space, &counts, move->to, move->newSize);
    }
    return addressSpaceMayExpand(space, counts, region->flags, (move->newSize - kept) / PAGE_SIZE);
}

// mremap_to: MREMAP_FIXED or MREMAP_DONTUNMAP. Linux unmaps the new range, and the tail of a block made shorter, before
// its last checks; here both go with the move (addressSpaceMove), so a refusal changes nothing.
static int64_t moveTo(struct AddressSpace *space, const struct Region *region, struct RegionMove *move,
                      uint64_t flags) {
    if (move->to % PAGE_SIZE != 0 || move->newSize > MMAP_TASK_SIZE || move->to > MMAP_TASK_SIZE - move->newSize ||
        (move->from + move->oldSize > move->to && move->to + move->newSize > move->from)) {
        return -EINVAL;
    }
    if (space->regionCount + 5 >= space->memory->maxMapCount) {
        return -ENOMEM;
    }
    bool shrinks = move->oldSize > move->newSize;
    if (shrinks && move->oldSize > MMAP_TASK_SIZE - move->from) {
        return -EINVAL;
    }
    int error = checkBlock(region, move->from, shrinks ? move->newSize : move->oldSize, move->newSize, flags);
    if (error == 0 && !mayMoveTo(space, region, move, flags)) {
        error = -ENOMEM;
    }
    if (error == 0) {
        error = (flags & MREMAP_FIXED) != 0 ? mmapCheckAddress(space, move->to, move->newSize)
                                            : findAddress(space, move, move->to, &move->to);
    }
    return error != 0 ? error : moveBlock(space, region, move);
}

// Grown in place, else moved. The charge is the same either way, so it comes first.
static int64_t grow(struct AddressSpace *space, const struct Region *region, struct RegionMove *move, uint64_t flags) {
    int error = checkBlock(region, move->from, move->oldSize, move->newSize, flags);
    if (error != 0) {
        return error;
    }
    uint64_t end = move->from + move->oldSize;
    uint64_t added = move->newSize - move->oldSize;
    if (!addressSpaceMayExpand(space, space->pageCounts, region->flags, added / PAGE_SIZE) ||
        ((region->flags & REGION_ACCOUNT) != 0 && !mmapEnoughMemory(space, added))) {
        return -ENOMEM;
    }
    if (end == region->end && addressSpaceExtend(space, end, added) == 0) {
        return (int64_t)move->from;
    }
    if ((flags & MREMAP_MAYMOVE) == 0) {
        return -ENOMEM;
    }
    error = findAddress(space, move, 0, &move->to);
    return error != 0 ? error : moveBlock(space, region, move);
}

static int64_t change(struct AddressSpace *space, const struct MremapRequest *request) {
    uint64_t flags = request->flags;
    bool mayMove = (flags & MREMAP_MAYMOVE) != 0;
    bool keepOld = (flags & MREMAP_DONTUNMAP) != 0;
    if ((flags & ~(MREMAP_MAYMOVE | MREMAP_FIXED | MREMAP_DONTUNMAP)) != 0 ||
        ((flags & (MREMAP_FIXED | MREMAP_DONTUNMAP)) != 0 && !mayMove) ||
        (keepOld && request->oldLength != request->newLength) || request->address % PAGE_SIZE != 0) {
        return -EINVAL;
    }
    struct RegionMove move = {
        .from = request->address,
        .oldSize = pageUp(request->oldLength),
        .to = request->newAddress,
        .newSize = pageUp(request->newLength),
        .keepOld = keepOld,
    };
    if (move.newSize == 0) {
        return -EINVAL;
    }
    const struct Region *region = addressSpaceFindRegion(space, move.from);
    if (region == nullptr || region->start > move.from) {
        return -EFAULT;
    }
    if ((flags & (MREMAP_FIXED | MREMAP_DONTUNMAP)) != 0) {
        return moveTo(space, region, &move, flags);
    }
    if (move.oldSize > move.newSize) {
        int error = addressSpaceUnmap(space, move.from + move.newSize, move.oldSize - move.newSize);
        return error != 0 ? error : (int64_t)move.from;
    }
    return move.oldSize == move.newSize ? (int64_t)move.from : grow(space, region, &move, flags);
}

// sys_mremap's last step: a locked block's growth, wherever the block now is, to be faulted in.
int64_t mremapChange(struct AddressSpace *space, const struct MremapRequest *request, struct PopulateRange *populate) {
    *populate = (struct PopulateRange){};
    int64_t result = change(space, request);
    uint64_t oldSize = pageUp(request->oldLength);
    uint64_t newSize = pageUp(request->newLength);
    if (result < 0 || newSize <= oldSize) {
        return result;
    }
    const struct Region *region = addressSpaceFindRegion(space, (uint64_t)result);
    if ((region->flags & REGION_LOCKED) != 0) {
        *populate = (struct PopulateRange){.start = (uint64_t)result + oldSize, .length = newSize - oldSize};
    }
    return result;
}
