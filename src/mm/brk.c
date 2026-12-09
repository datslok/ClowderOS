// brk(2) (mm/brk.h), by Linux v6.12's sys_brk, check_brk_limits and do_brk_flags (mm/mmap.c).
#include "mm/brk.h"

#include "arch/page.h"
#include "mm/mmap.h"

// VM_DATA_DEFAULT_FLAGS on x86-64: readable and writable; executable only with READ_IMPLIES_EXEC, which a 64-bit
// program never has (elf_read_implies_exec); charged, as do_brk_flags.
static constexpr enum RegionFlags HEAP_FLAGS = REGION_READ | REGION_WRITE | REGION_ACCOUNT;

// The pages from newEnd up to oldEnd unmapped; refused where no region lies (sys_brk's vma_find).
static bool shrink(struct AddressSpace *space, uint64_t newEnd, uint64_t oldEnd) {
    const struct Region *region = addressSpaceFindRegion(space, newEnd);
    if (region == nullptr || region->start >= oldEnd) {
        return false;
    }
    return addressSpaceUnmap(space, newEnd, oldEnd - newEnd) == 0;
}

// check_data_rlimit: the heap up to address and the program's own data, in bytes.
static bool withinDataLimit(const struct AddressSpace *space, uint64_t address) {
    uint64_t limit = space->memory->limit(space->memory->context, RLIMIT_DATA).soft;
    return limit == RLIM_INFINITY || address - space->startBrk + (space->endData - space->startData) <= limit;
}

// check_brk_limits; then a page kept free below the next region, its guard gap below a stack (vm_start_gap); then
// do_brk_flags' checks and its region. A newEnd wrapped to 0 makes a length past MMAP_TASK_SIZE.
static bool grow(struct AddressSpace *space, uint64_t oldEnd, uint64_t newEnd) {
    uint64_t length = newEnd - oldEnd;
    if (mmapCheckAddress(space, oldEnd, length) != 0) {
        return false;
    }
    enum RegionFlags flags = HEAP_FLAGS | space->defaultFlags;
    if (!addressSpaceRangeIsFree(space, oldEnd, length + PAGE_SIZE) ||
        !addressSpaceMayExpand(space, space->pageCounts, flags, length / PAGE_SIZE) ||
        !mmapEnoughMemory(space, length)) {
        return false;
    }
    return addressSpaceAddRegionAbove(space, oldEnd, length, flags, space->startBrk) == 0;
}

// Without CONFIG_COMPAT_BRK the floor is startBrk, not the end of data: Linux's own default is on, but its help
// says off is safe after 2000, and the loader randomizes the break as off does (CONFIG_COMPAT_BRK's
// randomize_va_space 2 lowers the floor only for programs whose break was not randomized).
uint64_t brkChange(struct AddressSpace *space, uint64_t address) {
    if (address < space->startBrk || !withinDataLimit(space, address)) {
        return space->brk;
    }
    uint64_t newEnd = pageUp(address);
    uint64_t oldEnd = pageUp(space->brk);
    bool done =
        newEnd == oldEnd || (address <= space->brk ? shrink(space, newEnd, oldEnd) : grow(space, oldEnd, newEnd));
    if (done) {
        space->brk = address;
    }
    return space->brk;
}

struct PopulateRange brkPopulateRange(const struct AddressSpace *space, uint64_t oldBrk) {
    uint64_t oldEnd = pageUp(oldBrk);
    uint64_t newEnd = pageUp(space->brk);
    if ((space->defaultFlags & REGION_LOCKED) == 0 || newEnd <= oldEnd) {
        return (struct PopulateRange){};
    }
    return (struct PopulateRange){.start = oldEnd, .length = newEnd - oldEnd};
}
