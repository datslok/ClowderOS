#include "mm/mmap.h"

#include "arch/paging.h"
#include "lib/errno.h"

static constexpr uint64_t FOUR_GIB = 1ull << 32;
// hstate_sizelog's sizes: the default, 2 MiB. Linux also knows 1 GiB (30) on a CPU with 1 GiB pages; that size joins
// with the huge page pool.
static constexpr uint64_t HUGE_SIZE_LOG_2MIB = 21;

uint64_t mmapRandomizePage(uint64_t start, uint64_t range, uint64_t word) {
    range -= pageUp(start) - start;
    start = pageUp(start);
    uint64_t pages = range / PAGE_SIZE;
    return pages == 0 ? start : start + word % pages * PAGE_SIZE;
}

// ksys_mmap_pgoff's MAP_HUGETLB: hugetlb_file_setup fails with -ENOMEM while the pool is empty, as Linux's is until
// vm.nr_hugepages is set.
static int64_t mapHugePages(uint64_t flags) {
    uint64_t sizeLog = (flags >> MAP_HUGE_SHIFT) & MAP_HUGE_MASK;
    return sizeLog == 0 || sizeLog == HUGE_SIZE_LOG_2MIB ? -ENOMEM : -EINVAL;
}

// round_hint_to_min: a hint below mmap_min_addr moved up to it.
static uint64_t roundHintToMinimum(const struct AddressSpace *space, uint64_t hint) {
    hint &= ~(PAGE_SIZE - 1);
    uint64_t minimum = space->memory->mmapMinAddress;
    return hint != 0 && hint < minimum ? pageUp(minimum) : hint;
}

// arch_get_unmapped_area: bottom-up in [begin, end), the hint first, page-aligned already.
static int searchUp(const struct AddressSpace *space, uint64_t hint, uint64_t length, uint64_t begin, uint64_t end,
                    uint64_t *address) {
    if (length > end) {
        return -ENOMEM;
    }
    if (hint != 0 && end - length >= hint && addressSpaceRangeIsFree(space, hint, length)) {
        *address = hint;
        return 0;
    }
    return addressSpaceFindGap(space, length, begin, end, false, address);
}

// find_start_end for MAP_32BIT: 1 GiB, or a random page in the 32 MiB above it.
static uint64_t start32Bit(const struct AddressSpace *space) {
    if (!space->randomize) {
        return MMAP_32BIT_START;
    }
    const struct AddressSpaceMemory *memory = space->memory;
    return mmapRandomizePage(MMAP_32BIT_START, MMAP_32BIT_RANGE, memory->random(memory->context));
}

// arch_get_unmapped_area_topdown: MAP_FIXED's address as given; MAP_32BIT bottom-up; the hint if it fits below
// TASK_SIZE; the search down from mmapBase; then, as a failed mmap likely ends the program, bottom-up from the legacy
// base. Linux 6.12 also aligns anonymous mappings of 2 MiB multiples to 2 MiB for transparent huge pages; that comes
// with them.
static int pickAddress(const struct AddressSpace *space, uint64_t hint, uint64_t length, uint64_t flags,
                       uint64_t *address) {
    if (length > MMAP_TASK_SIZE) {
        return -ENOMEM;
    }
    if ((flags & MAP_FIXED) != 0) {
        *address = hint;
        return 0;
    }
    if ((flags & MAP_32BIT) != 0) {
        return searchUp(space, hint, length, start32Bit(space), MMAP_32BIT_END, address);
    }
    if (hint != 0 && hint <= MMAP_TASK_SIZE - length && addressSpaceRangeIsFree(space, hint, length)) {
        *address = hint;
        return 0;
    }
    uint64_t low = (flags & MAP_ABOVE4G) != 0 ? FOUR_GIB : PAGE_SIZE;
    if (addressSpaceFindGap(space, length, low, space->mmapBase, true, address) == 0) {
        return 0;
    }
    return searchUp(space, hint, length, space->mmapLegacyBase, MMAP_TASK_SIZE, address);
}

bool mmapEnoughMemory(const struct AddressSpace *space, uint64_t length) {
    return length / PAGE_SIZE <= space->memory->totalPages(space->memory->context);
}

// security_mmap_addr's cap_mmap_addr lets a program with CAP_SYS_RAWIO map below mmap_min_addr; capabilities come
// with credentials, and until then no program has it.
int mmapCheckAddress(const struct AddressSpace *space, uint64_t address, uint64_t length) {
    if (length > MMAP_TASK_SIZE || address > MMAP_TASK_SIZE - length) {
        return -ENOMEM;
    }
    if (address % PAGE_SIZE != 0) {
        return -EINVAL;
    }
    return address < space->memory->mmapMinAddress ? -EPERM : 0;
}

int mmapPickAddress(const struct AddressSpace *space, uint64_t hint, uint64_t length, uint64_t flags,
                    uint64_t *address) {
    int error = pickAddress(space, hint, length, flags, address);
    return error != 0 ? error : mmapCheckAddress(space, *address, length);
}

enum RegionFlags mmapAccess(uint64_t prot) {
    enum RegionFlags access = 0;
    access |= (prot & PROT_READ) != 0 ? REGION_READ : 0;
    access |= (prot & PROT_WRITE) != 0 ? REGION_WRITE : 0;
    access |= (prot & PROT_EXEC) != 0 ? REGION_EXEC : 0;
    return access;
}

// A droppable mapping's flags: its pages may go at any time, so it is not charged, nor kept by a fork or a core dump.
static constexpr enum RegionFlags DROPPABLE_FLAGS =
    REGION_DROPPABLE | REGION_NO_RESERVE | REGION_WIPE_ON_FORK | REGION_DONT_DUMP;

// calc_vm_flag_bits, and do_mmap's for the type and VM_NORESERVE.
static enum RegionFlags regionFlags(uint64_t prot, uint64_t flags) {
    uint64_t type = flags & MAP_TYPE;
    return mmapAccess(prot) | ((flags & MAP_GROWSDOWN) != 0 ? REGION_GROWS_DOWN : 0) |
           ((flags & MAP_LOCKED) != 0 ? REGION_LOCKED : 0) | ((flags & MAP_NORESERVE) != 0 ? REGION_NO_RESERVE : 0) |
           (type == MAP_SHARED ? REGION_SHARED : 0) | (type == MAP_DROPPABLE ? DROPPABLE_FLAGS : 0);
}

// do_mmap's switch on the type for anonymous memory, and whether the mapping is charged against RAM: a private
// writable one (accountable_mapping) or a shared one (shmem's shmem_acct_size), unless MAP_NORESERVE or droppable.
// Shared memory behaves as private until fork; droppable pages are never dropped until memory is reclaimed.
static int checkType(uint64_t flags, enum RegionFlags region, bool *charged) {
    bool growsDown = (region & REGION_GROWS_DOWN) != 0;
    bool noReserve = (flags & MAP_NORESERVE) != 0;
    switch (flags & MAP_TYPE) {
    case MAP_SHARED:
        if (growsDown) {
            return -EINVAL;
        }
        *charged = !noReserve;
        return 0;
    case MAP_DROPPABLE:
        if ((flags & MAP_LOCKED) != 0 || growsDown) {
            return -EINVAL;
        }
        *charged = false;
        return 0;
    case MAP_PRIVATE:
        *charged = !noReserve && (region & REGION_WRITE) != 0;
        return 0;
    default:
        return -EINVAL;
    }
}

int64_t mmapMap(struct AddressSpace *space, const struct MmapRequest *request, uint64_t *populate) {
    *populate = 0;
    uint64_t flags = request->flags;
    if (request->offset % PAGE_SIZE != 0) {
        return -EINVAL;
    }
    if ((flags & MAP_ANONYMOUS) == 0) {
        return -EBADF;
    }
    if ((flags & MAP_HUGETLB) != 0) {
        return mapHugePages(flags);
    }
    if (request->length == 0) {
        return -EINVAL;
    }
    if ((flags & MAP_FIXED_NOREPLACE) != 0) {
        flags |= MAP_FIXED;
    }
    uint64_t hint = (flags & MAP_FIXED) != 0 ? request->address : roundHintToMinimum(space, request->address);
    uint64_t length = pageUp(request->length);
    if (length == 0 || space->regionCount > space->memory->maxMapCount) {
        return -ENOMEM;
    }
    uint64_t address = 0;
    int error = mmapPickAddress(space, hint, length, flags, &address);
    if (error != 0) {
        return error;
    }
    if ((flags & MAP_FIXED_NOREPLACE) != 0) {
        const struct Region *region = addressSpaceFindRegion(space, address);
        if (region != nullptr && region->start < address + length) {
            return -EEXIST;
        }
    }
    enum RegionFlags region = regionFlags(request->prot, flags) | space->defaultFlags;
    bool charged = false;
    error = checkType(flags, region, &charged);
    if (error != 0) {
        return error;
    }
    uint64_t replaced = addressSpaceCountRange(space, address, address + length).mapped;
    if (!addressSpaceMayExpand(space, space->pageCounts, region, length / PAGE_SIZE - replaced)) {
        return -ENOMEM;
    }
    // Linux charges only the pages a MAP_FIXED adds over charged ones it replaces; the difference shows only for a
    // mapping larger than RAM.
    if (charged && !mmapEnoughMemory(space, length)) {
        return -ENOMEM;
    }
    // A shared mapping's charge is its file's in Linux, not the region's.
    region |= charged && (region & REGION_SHARED) == 0 ? REGION_ACCOUNT : 0;
    error = addressSpaceMapRegion(space, address, length, region);
    if (error != 0) {
        return error;
    }
    if ((region & REGION_LOCKED) != 0 || (flags & (MAP_POPULATE | MAP_NONBLOCK)) == MAP_POPULATE) {
        *populate = length;
    }
    // Below MMAP_TASK_SIZE: positive as a result.
    return (int64_t)address;
}

// populate_vma_page_range for [start, stop) of region: nothing for one locked on fault, -EFAULT for one without
// access; else a write fault in a writable region (FOLL_WRITE), a read one in another (FOLL_FORCE), so each page is
// what the program's first touch would have made it, the first refusal ending it: -ENOMEM for no memory.
static int populateRegion(struct AddressSpace *space, const struct Region *region, uint64_t start, uint64_t stop,
                          uint64_t *faults) {
    if ((region->flags & REGION_LOCK_ON_FAULT) != 0) {
        return 0;
    }
    if ((region->flags & REGION_ACCESS) == 0) {
        return -EFAULT;
    }
    uint64_t code = PAGE_FAULT_USER | ((region->flags & REGION_WRITE) != 0 ? PAGE_FAULT_WRITE : 0);
    for (uint64_t address = start; address < stop; address += PAGE_SIZE) {
        enum AddressSpaceFault fault = addressSpaceFaultIn(space, address, code, faults);
        if (fault != FAULT_HANDLED) {
            return fault == FAULT_OUT_OF_MEMORY ? -ENOMEM : -EFAULT;
        }
    }
    return 0;
}

// __mm_populate: a region at a time, holes skipped (find_vma_intersection); with ignoreErrors a refusal skips the rest
// of its region, else it ends the walk.
static int populate(struct AddressSpace *space, uint64_t start, uint64_t length, bool ignoreErrors, uint64_t *faults) {
    uint64_t end = start + length;
    uint64_t address = start;
    while (address < end) {
        const struct Region *region = addressSpaceFindRegion(space, address);
        if (region == nullptr || region->start >= end) {
            return 0;
        }
        address = region->start > address ? region->start : address;
        uint64_t stop = region->end < end ? region->end : end;
        int error = populateRegion(space, region, address, stop, faults);
        if (error != 0 && !ignoreErrors) {
            return error;
        }
        address = stop;
    }
    return 0;
}

uint64_t mmapPopulate(struct AddressSpace *space, uint64_t start, uint64_t length) {
    uint64_t faults = 0;
    populate(space, start, length, true, &faults);
    return faults;
}

int mmapPopulateChecked(struct AddressSpace *space, uint64_t start, uint64_t length, uint64_t *faults) {
    return populate(space, start, length, false, faults);
}

// do_vmi_munmap's checks are addressSpaceUnmap's: a length wrapping when page-aligned becomes 0, refused with the rest.
int mmapUnmap(struct AddressSpace *space, uint64_t address, uint64_t length) {
    return addressSpaceUnmap(space, address, pageUp(length));
}
