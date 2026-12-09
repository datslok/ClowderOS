#include "mm/address_space.h"

#include "arch/paging.h"
#include "lib/errno.h"
#include "lib/memory.h"
#include "mm/mmap.h"
#include "mm/tlb.h"

// Linux's stack_guard_gap= takes pages, 256 by default (1 MiB). Linux's vm.mmap_min_addr is a sysctl, set on the
// command line as sysctl.vm.mmap_min_addr= since 5.8; its own default is 4 KiB (CONFIG_DEFAULT_MMAP_MIN_ADDR), the
// 64 KiB here what Debian, Fedora and Ubuntu set, as Linux's Kconfig help advises for x86. vm.max_map_count's default
// is Linux's DEFAULT_MAX_MAP_COUNT, USHRT_MAX less a margin of 5 for an ELF core dump's extra sections.
static int stackGuardGapPages = 256;
static uint64_t mmapMinAddress = 64 * 1024;
static int maxMapCount = 65535 - 5;
static bool ignoreDataLimit;

static const struct Setting ADDRESS_SPACE_SETTINGS[] = {
    {.name = "stack_guard_gap",
     .type = SETTING_INTEGER,
     .variable = &stackGuardGapPages,
     .minimum = 0,
     .maximum = INT32_MAX},
    {.name = "sysctl.vm.mmap_min_addr", .type = SETTING_SIZE, .variable = &mmapMinAddress, .maximum = USER_SPACE_END},
    {.name = "sysctl.vm.max_map_count",
     .type = SETTING_INTEGER,
     .variable = &maxMapCount,
     .minimum = 0,
     .maximum = INT32_MAX},
    {.name = "ignore_rlimit_data", .type = SETTING_BOOL, .variable = &ignoreDataLimit},
};
const struct SettingsTable addressSpaceSettings = SETTINGS_TABLE(ADDRESS_SPACE_SETTINGS);

uint64_t addressSpaceStackGuardGap(void) {
    return (uint64_t)stackGuardGapPages * PAGE_SIZE;
}

uint64_t addressSpaceMmapMinAddress(void) {
    return mmapMinAddress;
}

uint64_t addressSpaceMaxMapCount(void) {
    return (uint64_t)maxMapCount;
}

bool addressSpaceIgnoreDataLimit(void) {
    return ignoreDataLimit;
}

static uint64_t lastSpaceId;

int addressSpaceCreate(const struct AddressSpaceMemory *memory, struct AddressSpace **space) {
    struct AddressSpace *made = memory->allocate(memory->context);
    if (made == nullptr) {
        return -ENOMEM;
    }
    int error = pageTableCreate(memory->tables, &made->root);
    if (error != 0) {
        memory->free(memory->context, made);
        return error;
    }
    pageTableCopyKernelHalf(memory->tables, memory->kernelRoot, made->root);
    if (memory->userRoot != 0) {
        pageTableCopyKernelHalf(memory->tables, memory->userRoot, made->root + PAGE_SIZE);
    }
    made->id = __atomic_add_fetch(&lastSpaceId, 1, __ATOMIC_RELAXED);
    made->memory = memory;
    made->regions = (struct RbTree){};
    rwsemInit(&made->mmapLock);
    refcountInit(&made->users, 1);
    refcountInit(&made->references, 1);
    *space = made;
    return 0;
}

static struct Region *findRegion(const struct RbTree *regions, uint64_t address);

// Stored only once, so cores faulting in one region do not pass its cache line about.
static void markWritten(struct Region *region) {
    if (!__atomic_load_n(&region->written, __ATOMIC_RELAXED)) {
        __atomic_store_n(&region->written, true, __ATOMIC_RELAXED);
    }
}

static bool userRangeIsValid(uint64_t virtual, uint64_t size) {
    return (virtual | size) % PAGE_SIZE == 0 && size != 0 && virtual < USER_SPACE_END &&
           size <= USER_SPACE_END - virtual;
}

static void holdPage(struct AddressSpace *space) {
    __atomic_fetch_add(&space->heldPages, 1, __ATOMIC_RELAXED);
}

uint64_t addressSpacePeakPages(const struct AddressSpace *space) {
    // The count first: pages let go of after it are in the peak read next.
    uint64_t held = __atomic_load_n(&space->heldPages, __ATOMIC_ACQUIRE);
    uint64_t peak = __atomic_load_n(&space->peakPages, __ATOMIC_RELAXED);
    return held > peak ? held : peak;
}

// Only ever up, as threads dropping pages under the read lock race here.
static void raisePeak(struct AddressSpace *space, uint64_t held) {
    uint64_t peak = __atomic_load_n(&space->peakPages, __ATOMIC_RELAXED);
    while (held > peak &&
           !__atomic_compare_exchange_n(&space->peakPages, &peak, held, true, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
    }
}

// The count can pass its peak only by growing, so the peak is noted just before it shrinks (update_hiwater_rss) and
// growing costs nothing more. Released by the subtraction, so whoever reads the lower count sees the peak; noted again
// for pages another thread got in between.
static void letGoOfPages(struct AddressSpace *space, uint64_t count) {
    raisePeak(space, __atomic_load_n(&space->heldPages, __ATOMIC_RELAXED));
    raisePeak(space, __atomic_fetch_sub(&space->heldPages, count, __ATOMIC_RELEASE));
}

int addressSpaceMapZeroed(struct AddressSpace *space, uint64_t virtual, uint64_t size, uint64_t rights) {
    if (!userRangeIsValid(virtual, size) || (rights & ~(PAGE_WRITE | PAGE_NO_EXECUTE)) != 0) {
        return -EINVAL;
    }
    const struct AddressSpaceMemory *memory = space->memory;
    for (uint64_t offset = 0; offset < size; offset += PAGE_SIZE) {
        uint64_t physical = 0;
        int error = memory->pages->allocate(memory->pages->context, &physical);
        if (error != 0) {
            return error;
        }
        error = pageTableMap(memory->tables, space->root, virtual + offset, physical, PAGE_SIZE, rights | PAGE_USER,
                             PAGE_SIZE);
        if (error != 0) {
            memory->pages->free(memory->pages->context, physical);
            return error;
        }
        holdPage(space);
    }
    struct Region *region = findRegion(&space->regions, virtual);
    if (region != nullptr && region->start <= virtual) {
        markWritten(region);
    }
    return 0;
}

int addressSpaceCopyIn(struct AddressSpace *space, uint64_t virtual, const void *bytes, uint64_t size) {
    if (virtual >= USER_SPACE_END || size > USER_SPACE_END - virtual) {
        return -EFAULT;
    }
    const struct AddressSpaceMemory *memory = space->memory;
    const unsigned char *from = bytes;
    while (size > 0) {
        struct PageTranslation translation = {};
        if (pageTableTranslate(memory->tables, space->root, virtual, &translation) != 0 ||
            (translation.flags & PAGE_USER) == 0) {
            return -EFAULT;
        }
        // Only 4 KiB pages are mapped for user code (addressSpaceMapZeroed).
        uint64_t offset = virtual % PAGE_SIZE;
        uint64_t piece = PAGE_SIZE - offset < size ? PAGE_SIZE - offset : size;
        unsigned char *page = memory->pages->reach(memory->pages->context, translation.physical - offset);
        memcpy(page + offset, from, piece);
        from += piece;
        virtual += piece;
        size -= piece;
    }
    return 0;
}

static struct Region *regionOf(struct RbNode *node) {
    return RB_ENTRY(node, struct Region, node);
}

// find_vma's walk: the lowest region ending above address.
static struct Region *findRegion(const struct RbTree *regions, uint64_t address) {
    struct Region *found = nullptr;
    for (struct RbNode *node = regions->root; node != nullptr;) {
        struct Region *region = regionOf(node);
        if (region->end > address) {
            found = region;
            if (region->start <= address) {
                break;
            }
            node = node->left;
        } else {
            node = node->right;
        }
    }
    return found;
}

const struct Region *addressSpaceFindRegion(const struct AddressSpace *space, uint64_t address) {
    return findRegion(&space->regions, address);
}

static constexpr enum RegionFlags REGION_FLAGS = REGION_ACCESS | REGION_SHARED | REGION_GROWS_DOWN | REGION_LOCK_FLAGS |
                                                 REGION_SEQUENTIAL_READ | REGION_RANDOM_READ | REGION_DONT_COPY |
                                                 REGION_DONT_EXPAND | REGION_ACCOUNT | REGION_NO_RESERVE |
                                                 REGION_WIPE_ON_FORK | REGION_DONT_DUMP | REGION_DROPPABLE;

// Whether a range with flags touching region may become part of it.
static bool mayJoin(const struct Region *region, enum RegionFlags flags) {
    return region->flags == flags && (flags & REGION_DONT_EXPAND) == 0;
}

// Whether an edge at address would cut a special mapping, which Linux refuses.
static bool cutsSpecial(const struct AddressSpace *space, uint64_t address) {
    const struct Region *region = findRegion(&space->regions, address);
    return region != nullptr && region->special != nullptr && region->start < address;
}

// The kernel's pages in a space: shared by all, so neither written nor freed.
static bool isKernelsPage(const struct AddressSpaceMemory *memory, uint64_t physical) {
    return physical == memory->zeroPage || physicalRangeHolds(&memory->kernelImage, physical);
}

// vm_get_page_prot: the leaf bits of a page in a region with flags, one with any access.
static uint64_t rightsFor(enum RegionFlags flags) {
    return ((flags & REGION_WRITE) != 0 ? PAGE_WRITE : 0) | ((flags & REGION_EXEC) != 0 ? 0 : PAGE_NO_EXECUTE);
}

static struct Region *nextRegion(struct Region *region) {
    struct RbNode *next = rbNext(&region->node);
    return next != nullptr ? regionOf(next) : nullptr;
}

static uint64_t largestGapOf(const struct RbNode *node) {
    return node != nullptr ? RB_ENTRY(node, const struct Region, node)->largestGap : 0;
}

static void updateLargestGap(struct RbNode *node) {
    struct Region *region = regionOf(node);
    uint64_t largest = region->gap;
    largest = largestGapOf(node->left) > largest ? largestGapOf(node->left) : largest;
    region->largestGap = largestGapOf(node->right) > largest ? largestGapOf(node->right) : largest;
}

// Linux's vm_start_gap: where the free room below a region ends, a stack's guard gap below its start.
static uint64_t startGap(const struct AddressSpace *space, const struct Region *region) {
    uint64_t guard = (region->flags & REGION_GROWS_DOWN) != 0 ? space->memory->stackGuardGap : 0;
    return region->start > guard ? region->start - guard : 0;
}

// The region's gap recomputed, from previousEnd, the end of the one below, then every value above it in the tree.
static void setPreviousEnd(struct AddressSpace *space, struct Region *region, uint64_t previousEnd) {
    region->previousEnd = previousEnd;
    uint64_t end = startGap(space, region);
    region->gap = end > previousEnd ? end - previousEnd : 0;
    rbPropagate(&region->node, updateLargestGap);
}

// Linux's is_data_mapping.
static bool isData(enum RegionFlags flags) {
    return (flags & (REGION_WRITE | REGION_SHARED | REGION_GROWS_DOWN)) == REGION_WRITE;
}

// Linux's vm_stat_account, and locked_vm: bytes, page-aligned, more (or fewer) in a region with flags. Called where a
// region's edges or flags change, so every way to change a space keeps the counts, where Linux changes locked_vm by
// hand in each call (mlock_fixup, mmap_region, move_vma, the unmap, stack growth).
static void countBytes(struct PageCounts *counts, enum RegionFlags flags, int64_t bytes) {
    uint64_t pages = (uint64_t)(bytes / (int64_t)PAGE_SIZE);
    counts->mapped += pages;
    counts->data += isData(flags) ? pages : 0;
    counts->locked += (flags & REGION_LOCKED) != 0 ? pages : 0;
}

static int64_t regionBytes(const struct Region *region) {
    return (int64_t)(region->end - region->start);
}

// A region's edges moved in place: no region lies in between, so the tree's order holds; the gaps on either side
// change.
static void setStart(struct AddressSpace *space, struct Region *region, uint64_t start) {
    countBytes(&space->pageCounts, region->flags, (int64_t)(region->start - start));
    region->start = start;
    setPreviousEnd(space, region, region->previousEnd);
}

static void setEnd(struct AddressSpace *space, struct Region *region, uint64_t end) {
    countBytes(&space->pageCounts, region->flags, (int64_t)(end - region->end));
    region->end = end;
    struct Region *next = nextRegion(region);
    if (next != nullptr) {
        setPreviousEnd(space, next, end);
    }
}

// No region overlaps, so comparing starts places it; then its gap and the one above it.
static void insertRegion(struct AddressSpace *space, struct Region *region) {
    struct RbNode *parent = nullptr;
    struct RbNode **link = &space->regions.root;
    while (*link != nullptr) {
        parent = *link;
        link = region->start < regionOf(parent)->start ? &parent->left : &parent->right;
    }
    region->gap = 0;
    rbInsert(&space->regions, &region->node, parent, link, updateLargestGap);
    struct RbNode *below = rbPrevious(&region->node);
    setPreviousEnd(space, region, below != nullptr ? regionOf(below)->end : 0);
    setEnd(space, region, region->end);
    countBytes(&space->pageCounts, region->flags, regionBytes(region));
    space->regionCount++;
}

static void eraseRegion(struct AddressSpace *space, struct Region *region) {
    struct Region *next = nextRegion(region);
    rbErase(&space->regions, &region->node, updateLargestGap);
    if (next != nullptr) {
        setPreviousEnd(space, next, region->previousEnd);
    }
    countBytes(&space->pageCounts, region->flags, -regionBytes(region));
    space->regionCount--;
    space->memory->freeRegion(space->memory->context, region);
}

// upper, touching lower from above, becomes part of it.
static void joinRegions(struct AddressSpace *space, struct Region *lower, struct Region *upper) {
    uint64_t end = upper->end;
    lower->written |= upper->written;
    eraseRegion(space, upper);
    setEnd(space, lower, end);
}

bool addressSpaceMayExpand(const struct AddressSpace *space, struct PageCounts counts, enum RegionFlags flags,
                           uint64_t pages) {
    const struct AddressSpaceMemory *memory = space->memory;
    if (counts.mapped + pages > memory->limit(memory->context, RLIMIT_AS).soft / PAGE_SIZE) {
        return false;
    }
    if (!isData(flags)) {
        return true;
    }
    struct ResourceLimit limit = memory->limit(memory->context, RLIMIT_DATA);
    uint64_t data = counts.data + pages;
    if (data <= (limit.soft == 0 ? limit.hard : limit.soft) / PAGE_SIZE) {
        return true;
    }
    memory->dataLimitPassed(memory->context, data * PAGE_SIZE, limit.soft);
    return memory->ignoreDataLimit;
}

struct PageCounts addressSpaceCountRange(const struct AddressSpace *space, uint64_t start, uint64_t end) {
    struct PageCounts counts = {};
    struct Region *region = findRegion(&space->regions, start);
    while (region != nullptr && region->start < end) {
        uint64_t from = region->start > start ? region->start : start;
        uint64_t to = region->end < end ? region->end : end;
        countBytes(&counts, region->flags, (int64_t)(to - from));
        region = nextRegion(region);
    }
    return counts;
}

// acct_stack_growth: whether region may start at start. RLIMIT_MEMLOCK's check comes with mlock.
static bool mayGrowTo(const struct AddressSpace *space, const struct Region *region, uint64_t start) {
    const struct AddressSpaceMemory *memory = space->memory;
    uint64_t added = region->start - start;
    return addressSpaceMayExpand(space, space->pageCounts, region->flags, added / PAGE_SIZE) &&
           region->end - start <= memory->limit(memory->context, RLIMIT_STACK).soft && mmapEnoughMemory(space, added);
}

// expand_downwards: region, growing down, takes the page holding address.
static bool growStack(struct AddressSpace *space, struct Region *region, uint64_t address) {
    const struct AddressSpaceMemory *memory = space->memory;
    uint64_t start = address & ~(PAGE_SIZE - 1);
    if ((region->flags & REGION_GROWS_DOWN) == 0 || start < memory->mmapMinAddress) {
        return false;
    }
    struct RbNode *before = rbPrevious(&region->node);
    if (before != nullptr) {
        const struct Region *below = regionOf(before);
        if ((below->flags & REGION_GROWS_DOWN) == 0 && (below->flags & REGION_ACCESS) != 0 &&
            start - below->end < memory->stackGuardGap) {
            return false;
        }
    }
    if (!mayGrowTo(space, region, start)) {
        return false;
    }
    setStart(space, region, start);
    return true;
}

// Linux's access_error, without its shadow stack and SGX bits, which nothing enables. No look at REGION_EXEC, as
// Linux: a fetch from a region without it maps a page without execute rights, and faults again on it, present.
static bool accessError(uint64_t errorCode, const struct Region *region) {
    if ((errorCode & PAGE_FAULT_KEY) != 0) {
        return true;
    }
    if ((errorCode & PAGE_FAULT_WRITE) != 0) {
        return (region->flags & REGION_WRITE) == 0;
    }
    if ((errorCode & PAGE_FAULT_PROTECTION) != 0) {
        return true;
    }
    return (region->flags & REGION_ACCESS) == 0;
}

// What a page of region shows until the program writes to it: a special mapping's page, else the zero page.
static uint64_t sharedPageAt(const struct AddressSpace *space, const struct Region *region, uint64_t page) {
    return region->special != nullptr ? region->special->physical + (page - region->start) : space->memory->zeroPage;
}

// A page of the program's own, holding what the shared one shows: zeroed, so only a special mapping's is copied.
static int allocatePage(const struct AddressSpace *space, const struct Region *region, uint64_t page,
                        uint64_t *physical) {
    const struct PageTableMemory *pages = space->memory->pages;
    int error = pages->allocate(pages->context, physical);
    if (error == 0 && region->special != nullptr) {
        memcpy(pages->reach(pages->context, *physical), pages->reach(pages->context, sharedPageAt(space, region, page)),
               PAGE_SIZE);
    }
    return error;
}

// The program's own page at page: FAULT_HANDLED, or FAULT_OUT_OF_MEMORY with nothing mapped (tables made stay).
static enum AddressSpaceFault mapNewPage(struct AddressSpace *space, const struct Region *region, uint64_t page,
                                         uint64_t rights) {
    const struct AddressSpaceMemory *memory = space->memory;
    uint64_t physical = 0;
    if (allocatePage(space, region, page, &physical) != 0) {
        return FAULT_OUT_OF_MEMORY;
    }
    if (pageTableMap(memory->tables, space->root, page, physical, PAGE_SIZE, rights, PAGE_SIZE) != 0) {
        memory->pages->free(memory->pages->context, physical);
        return FAULT_OUT_OF_MEMORY;
    }
    holdPage(space);
    return FAULT_HANDLED;
}

// Once present entries changed: the generation raised (release, so a core seeing it sees them), then this core, and
// with freedTables the other cores that had the space.
static void flushChanged(struct AddressSpace *space, uint64_t start, uint64_t pages, bool freedTables) {
    const struct AddressSpaceMemory *memory = space->memory;
    uint64_t generation = __atomic_add_fetch(&space->tlbGeneration, 1, __ATOMIC_RELEASE);
    memory->flush(memory->context, space, generation, start, pages, freedTables);
}

// wp_page_copy from the shared page. The new one is had first, so running out leaves the shared one mapped.
static enum AddressSpaceFault replaceSharedPage(struct AddressSpace *space, const struct Region *region, uint64_t page,
                                                uint64_t rights) {
    const struct AddressSpaceMemory *memory = space->memory;
    uint64_t physical = 0;
    if (allocatePage(space, region, page, &physical) != 0) {
        return FAULT_OUT_OF_MEMORY;
    }
    // Neither can fail: the page is mapped, 4 KiB, its tables there.
    pageTableUnmap(memory->tables, space->root, page, PAGE_SIZE);
    pageTableMap(memory->tables, space->root, page, physical, PAGE_SIZE, rights, PAGE_SIZE);
    // A special mapping's page was counted already.
    if (region->special == nullptr) {
        holdPage(space);
    }
    flushChanged(space, page, 1, false);
    return FAULT_HANDLED;
}

// do_anonymous_page for a read, do_read_fault: the shared page, read-only.
static enum AddressSpaceFault mapSharedPage(struct AddressSpace *space, const struct Region *region, uint64_t page,
                                            uint64_t rights) {
    if (pageTableMap(space->memory->tables, space->root, page, sharedPageAt(space, region, page), PAGE_SIZE,
                     rights & ~PAGE_WRITE, PAGE_SIZE) != 0) {
        return FAULT_OUT_OF_MEMORY;
    }
    if (region->special != nullptr) {
        holdPage(space);
    }
    return FAULT_HANDLED;
}

// handle_mm_fault for anonymous memory and special mappings: do_anonymous_page, do_read_fault or do_cow_fault where
// nothing is mapped, do_wp_page on the shared page; a page already as the access needs (*alreadyThere) was a stale TLB
// entry. Rights from the region's flags.
static enum AddressSpaceFault mapPage(struct AddressSpace *space, struct Region *region, uint64_t address,
                                      uint64_t errorCode, bool *alreadyThere) {
    const struct AddressSpaceMemory *memory = space->memory;
    uint64_t page = address & ~(PAGE_SIZE - 1);
    bool write = (errorCode & PAGE_FAULT_WRITE) != 0;
    uint64_t rights = PAGE_USER | rightsFor(region->flags);
    struct PageTranslation translation = {};
    if (pageTableTranslate(memory->tables, space->root, page, &translation) != 0) {
        if (!write) {
            return mapSharedPage(space, region, page, rights);
        }
        markWritten(region);
        return mapNewPage(space, region, page, rights);
    }
    if (write && (translation.flags & PAGE_WRITE) == 0 && translation.physical == sharedPageAt(space, region, page)) {
        markWritten(region);
        return replaceSharedPage(space, region, page, rights);
    }
    *alreadyThere = true;
    return FAULT_HANDLED;
}

static enum AddressSpaceFault faultAt(struct AddressSpace *space, uint64_t address, uint64_t errorCode,
                                      bool *alreadyThere) {
    // No region reaches USER_SPACE_END, so nothing is found at or past it.
    struct Region *region = findRegion(&space->regions, address);
    if (region == nullptr) {
        return FAULT_MAP_ERROR;
    }
    if (region->start > address) {
        return (region->flags & REGION_GROWS_DOWN) != 0 ? FAULT_GROW_STACK : FAULT_MAP_ERROR;
    }
    if (accessError(errorCode, region)) {
        return FAULT_ACCESS_ERROR;
    }
    return mapPage(space, region, address, errorCode, alreadyThere);
}

enum AddressSpaceFault addressSpaceFault(struct AddressSpace *space, uint64_t address, uint64_t errorCode) {
    bool alreadyThere = false;
    return faultAt(space, address, errorCode, &alreadyThere);
}

enum AddressSpaceFault addressSpaceFaultIn(struct AddressSpace *space, uint64_t address, uint64_t errorCode,
                                           uint64_t *faults) {
    bool alreadyThere = false;
    enum AddressSpaceFault result = faultAt(space, address, errorCode, &alreadyThere);
    *faults += result == FAULT_HANDLED && !alreadyThere;
    return result;
}

// The regions looked up again, as they may have changed while the lock was let go for the write lock.
bool addressSpaceGrowStack(struct AddressSpace *space, uint64_t address) {
    struct Region *region = findRegion(&space->regions, address);
    return region != nullptr && (region->start <= address || growStack(space, region, address));
}

// [start, end) as a region, nothing there: merged with a like neighbour (one below only if it starts at joinFloor or
// above), else in spare's record (given back when a merge needs none), else a new one.
static int addRegion(struct AddressSpace *space, uint64_t start, uint64_t end, enum RegionFlags flags,
                     uint64_t joinFloor, struct Region *spare) {
    const struct AddressSpaceMemory *memory = space->memory;
    struct Region *above = findRegion(&space->regions, start);
    struct RbNode *belowNode = above != nullptr ? rbPrevious(&above->node) : rbLast(&space->regions);
    struct Region *below = belowNode != nullptr ? regionOf(belowNode) : nullptr;
    bool joinsBelow = below != nullptr && below->end == start && mayJoin(below, flags) && below->start >= joinFloor;
    bool joinsAbove = above != nullptr && above->start == end && mayJoin(above, flags);
    if ((joinsBelow || joinsAbove) && spare != nullptr) {
        memory->freeRegion(memory->context, spare);
    }
    if (joinsBelow && joinsAbove) {
        joinRegions(space, below, above);
        return 0;
    }
    if (joinsBelow) {
        setEnd(space, below, end);
        return 0;
    }
    if (joinsAbove) {
        setStart(space, above, start);
        return 0;
    }
    struct Region *region = spare != nullptr ? spare : memory->allocateRegion(memory->context);
    if (region == nullptr) {
        return -ENOMEM;
    }
    *region = (struct Region){.start = start, .end = end, .flags = flags};
    insertRegion(space, region);
    return 0;
}

int addressSpaceAddRegion(struct AddressSpace *space, uint64_t start, uint64_t size, enum RegionFlags flags) {
    return addressSpaceAddRegionAbove(space, start, size, flags, 0);
}

int addressSpaceAddRegionAbove(struct AddressSpace *space, uint64_t start, uint64_t size, enum RegionFlags flags,
                               uint64_t joinFloor) {
    if (!userRangeIsValid(start, size) || (flags & ~REGION_FLAGS) != 0) {
        return -EINVAL;
    }
    if (space->regionCount > space->memory->maxMapCount) {
        return -ENOMEM;
    }
    const struct Region *above = findRegion(&space->regions, start);
    if (above != nullptr && above->start < start + size) {
        return -EEXIST;
    }
    return addRegion(space, start, start + size, flags, joinFloor, nullptr);
}

int addressSpaceAddSpecial(struct AddressSpace *space, uint64_t start, const struct SpecialMapping *special) {
    int error = addressSpaceAddRegion(space, start, special->size, special->flags | REGION_DONT_EXPAND);
    if (error == 0) {
        findRegion(&space->regions, start)->special = special;
    }
    return error;
}

bool addressSpaceRangeIsFree(const struct AddressSpace *space, uint64_t start, uint64_t length) {
    const struct Region *region = findRegion(&space->regions, start);
    return region == nullptr || start + length <= startGap(space, region);
}

// What a gap search wants: length bytes within [low, high), low + length <= high.
struct GapSearch {
    const struct AddressSpace *space;
    uint64_t length;
    uint64_t low;
    uint64_t high;
};

// Where the gap below region, cut to the search's limits, gives room: its start, or UINT64_MAX for none.
static uint64_t fitBelow(const struct GapSearch *search, const struct Region *region, bool topDown) {
    uint64_t from = region->previousEnd > search->low ? region->previousEnd : search->low;
    uint64_t end = startGap(search->space, region);
    uint64_t to = end < search->high ? end : search->high;
    if (to <= from || to - from < search->length) {
        return UINT64_MAX;
    }
    return topDown ? to - search->length : from;
}

// The highest or lowest fit in node's subtree, its own gap between its subtrees' in address order: a subtree whose
// largest gap is too short is skipped, as is one lying wholly past a limit. Each node's left subtree's gaps end by
// its previousEnd, its right's start from its end. Recursion as deep as the tree, at most 2 log2(n + 1).
static uint64_t fitIn(const struct GapSearch *search, const struct RbNode *node, bool topDown) {
    if (largestGapOf(node) < search->length) {
        return UINT64_MAX;
    }
    const struct Region *region = RB_ENTRY(node, const struct Region, node);
    bool leftMayFit = region->previousEnd >= search->low + search->length;
    bool rightMayFit = region->end <= search->high - search->length;
    const struct RbNode *first = topDown ? node->right : node->left;
    const struct RbNode *second = topDown ? node->left : node->right;
    uint64_t found = UINT64_MAX;
    if (topDown ? rightMayFit : leftMayFit) {
        found = fitIn(search, first, topDown);
    }
    if (found == UINT64_MAX) {
        found = fitBelow(search, region, topDown);
    }
    if (found == UINT64_MAX && (topDown ? leftMayFit : rightMayFit)) {
        found = fitIn(search, second, topDown);
    }
    return found;
}

int addressSpaceFindGap(const struct AddressSpace *space, uint64_t length, uint64_t low, uint64_t high, bool topDown,
                        uint64_t *start) {
    low = low > space->memory->mmapMinAddress ? low : space->memory->mmapMinAddress;
    if (length == 0 || high < length || low > high - length) {
        return -ENOMEM;
    }
    const struct GapSearch search = {.space = space, .length = length, .low = low, .high = high};
    // The room above the last region, outside the tree's gaps: first when searching down, last when up.
    const struct RbNode *last = rbLast(&space->regions);
    uint64_t lastEnd = last != nullptr ? RB_ENTRY(last, const struct Region, node)->end : 0;
    uint64_t aboveFrom = lastEnd > low ? lastEnd : low;
    bool fitsAbove = aboveFrom <= high - length;
    uint64_t found = UINT64_MAX;
    if (topDown && fitsAbove) {
        found = high - length;
    }
    if (found == UINT64_MAX) {
        found = fitIn(&search, space->regions.root, topDown);
    }
    if (found == UINT64_MAX && fitsAbove) {
        found = aboveFrom;
    }
    if (found == UINT64_MAX) {
        return -ENOMEM;
    }
    *start = found;
    return 0;
}

// Linux's mmu_gather: what an unmap took out of the tables, kept until no TLB can reach it, then freed. A batch of 16
// on the stack, or for a longer range a page borrowed for it (512), as Linux's local batch and its batch pages; full,
// it is flushed and freed, and goes on.
static constexpr size_t GATHER_LOCAL = 16;
// A table's address carries this bit in the batch; a page's, 4 KiB-aligned, never does.
static constexpr uint64_t GATHERED_TABLE = 1;

struct Gather {
    struct AddressSpace *space;
    uint64_t *entries;
    size_t count;
    size_t most;
    uint64_t local[GATHER_LOCAL];
    // The borrowed page, 0 for none.
    uint64_t borrowed;
    // The addresses whose entries were cleared since the last flush, while cleared.
    uint64_t first;
    uint64_t last;
    bool cleared;
    // A table was taken out since then: the flush calls the other cores (Linux's freed_tables).
    bool tables;
    // The pages taken out since then that heldPages counts.
    uint64_t held;
};

// Linux's tlb_flush then tlb_batch_pages_flush: this core's entries for the range, one page at a time up to Linux's
// ceiling or all at once past it, the generation raised for cores that kept the space loaded; then the batch freed.
static void flushGather(struct Gather *gather) {
    struct AddressSpace *space = gather->space;
    const struct AddressSpaceMemory *memory = space->memory;
    if (gather->cleared) {
        uint64_t pages = (gather->last - gather->first) / PAGE_SIZE + 1;
        flushChanged(space, gather->first, pages > TLB_SINGLE_PAGE_FLUSH_CEILING ? 0 : pages, gather->tables);
        gather->cleared = false;
        gather->tables = false;
    }
    // Before they are freed, so the count and its peak never hold more than there was.
    if (gather->held != 0) {
        letGoOfPages(space, gather->held);
        gather->held = 0;
    }
    for (size_t index = 0; index < gather->count; index++) {
        uint64_t entry = gather->entries[index];
        if ((entry & GATHERED_TABLE) != 0) {
            memory->tables->free(memory->tables->context, entry & ~GATHERED_TABLE);
        } else {
            memory->pages->free(memory->pages->context, entry);
        }
    }
    gather->count = 0;
}

static void gatherAt(struct Gather *gather, uint64_t first, uint64_t last) {
    gather->first = !gather->cleared || first < gather->first ? first : gather->first;
    gather->last = !gather->cleared || last > gather->last ? last : gather->last;
    gather->cleared = true;
}

static void gatherEntry(struct Gather *gather, uint64_t entry) {
    if (gather->count == gather->most) {
        flushGather(gather);
    }
    gather->entries[gather->count++] = entry;
}

// The kernel's pages are every space's: their entries go, the pages stay.
static void gatherPage(void *context, uint64_t virtual, uint64_t physical, uint64_t size) {
    struct Gather *gather = context;
    gatherAt(gather, virtual, virtual + size - PAGE_SIZE);
    if (!isKernelsPage(gather->space->memory, physical)) {
        gatherEntry(gather, physical);
    }
    gather->held += physical != gather->space->memory->zeroPage;
}

// Marked before a full batch is flushed to make room, so that flush, after the table was taken out, is the table's.
static void gatherTable(void *context, uint64_t virtual, uint64_t physical) {
    struct Gather *gather = context;
    gatherAt(gather, virtual, virtual);
    gather->tables = true;
    gatherEntry(gather, physical | GATHERED_TABLE);
}

// The pages of [start, end) freed, and with freeTable (gatherTable, or nullptr to keep them) the tables lying within
// [floor, ceiling). A failed borrow leaves the batch on the stack.
static void releasePages(struct AddressSpace *space, uint64_t start, uint64_t end, uint64_t floor, uint64_t ceiling,
                         void (*freeTable)(void *context, uint64_t virtual, uint64_t physical)) {
    const struct AddressSpaceMemory *memory = space->memory;
    struct Gather gather = {.space = space, .most = GATHER_LOCAL};
    gather.entries = gather.local;
    if ((end - start) / PAGE_SIZE > GATHER_LOCAL &&
        memory->pages->allocate(memory->pages->context, &gather.borrowed) == 0) {
        gather.entries = memory->pages->reach(memory->pages->context, gather.borrowed);
        gather.most = PAGE_SIZE / sizeof(uint64_t);
    }
    const struct PageRelease release = {.page = gatherPage, .table = freeTable, .context = &gather};
    // Cannot fail: the range is valid, and the floor and ceiling hold it.
    pageTableRelease(memory->tables, space->root, start, end, floor, ceiling, &release);
    flushGather(&gather);
    if (gather.borrowed != 0) {
        memory->pages->free(memory->pages->context, gather.borrowed);
    }
}

// The pages of [start, end), which no region overlaps any more, and the tables only the gap there reaches: from the end
// of the region below to the start of the one above, Linux's floor and ceiling.
static void releaseRange(struct AddressSpace *space, uint64_t start, uint64_t end) {
    const struct Region *above = findRegion(&space->regions, start);
    const struct RbNode *last = rbLast(&space->regions);
    uint64_t floor = above != nullptr  ? above->previousEnd
                     : last != nullptr ? RB_ENTRY(last, const struct Region, node)->end
                                       : 0;
    uint64_t ceiling = above != nullptr ? above->start : USER_HALF_END;
    releasePages(space, start, end, floor, ceiling, gatherTable);
}

int addressSpaceDropPages(struct AddressSpace *space, uint64_t start, uint64_t size) {
    if (!userRangeIsValid(start, size)) {
        return -EINVAL;
    }
    releasePages(space, start, start + size, start, start + size, nullptr);
    return 0;
}

// Whether taking [start, end) out of the regions cuts region, the lowest ending above start, in two.
static bool cutsInTwo(const struct Region *region, uint64_t start, uint64_t end) {
    return region != nullptr && region->start < start && end < region->end;
}

// [start, end) taken out of every region, its pages left in the tables. One cut in two puts its upper half in the
// record spare; returns whether it did.
static bool removeRange(struct AddressSpace *space, uint64_t start, uint64_t end, struct Region *spare) {
    struct Region *region = findRegion(&space->regions, start);
    if (cutsInTwo(region, start, end)) {
        *spare = (struct Region){.start = end, .end = region->end, .flags = region->flags, .written = region->written};
        setEnd(space, region, start);
        insertRegion(space, spare);
        return true;
    }
    while (region != nullptr && region->start < end) {
        struct Region *next = nextRegion(region);
        if (region->start < start) {
            setEnd(space, region, start);
        } else if (region->end > end) {
            setStart(space, region, end);
        } else {
            eraseRegion(space, region);
        }
        region = next;
    }
    return false;
}

int addressSpaceUnmap(struct AddressSpace *space, uint64_t start, uint64_t size) {
    if (!userRangeIsValid(start, size)) {
        return -EINVAL;
    }
    const struct AddressSpaceMemory *memory = space->memory;
    uint64_t end = start + size;
    const struct Region *region = findRegion(&space->regions, start);
    if (region == nullptr || region->start >= end) {
        return 0;
    }
    struct Region *upper = nullptr;
    bool cuts = cutsInTwo(region, start, end);
    // One region more, refused at the limit as Linux's do_vmi_align_munmap.
    if (cuts && space->regionCount >= memory->maxMapCount) {
        return -ENOMEM;
    }
    if (cutsSpecial(space, start) || cutsSpecial(space, end)) {
        return -EINVAL;
    }
    if (cuts) {
        upper = memory->allocateRegion(memory->context);
        if (upper == nullptr) {
            return -ENOMEM;
        }
    }
    removeRange(space, start, end, upper);
    releaseRange(space, start, end);
    return 0;
}

int addressSpaceExtend(struct AddressSpace *space, uint64_t end, uint64_t size) {
    if (!userRangeIsValid(end, size) || end == 0) {
        return -EINVAL;
    }
    const struct Region *region = findRegion(&space->regions, end - 1);
    if (region == nullptr || region->end != end || region->special != nullptr) {
        return -EINVAL;
    }
    const struct Region *above = findRegion(&space->regions, end);
    if (above != nullptr && above->start < end + size) {
        return -EEXIST;
    }
    // Cannot fail: it joins region.
    return addRegion(space, end, end + size, region->flags, 0, nullptr);
}

// The records a move may need, had before anything changes.
struct MoveRecords {
    struct Region *moved;
    // The upper halves of a region cut in two at the new range and at the old one, nullptr where none is.
    struct Region *aboveNew;
    struct Region *aboveOld;
    // The old range's own region, its lock taken off, for a locked one kept (MREMAP_DONTUNMAP); nullptr otherwise.
    struct Region *unlocked;
};

static void freeRecord(const struct AddressSpaceMemory *memory, struct Region *record) {
    if (record != nullptr) {
        memory->freeRegion(memory->context, record);
    }
}

static void freeMoveRecords(const struct AddressSpaceMemory *memory, const struct MoveRecords *records) {
    freeRecord(memory, records->moved);
    freeRecord(memory, records->aboveNew);
    freeRecord(memory, records->aboveOld);
    freeRecord(memory, records->unlocked);
}

// A locked range kept is taken out of its region and put back unlocked, so it needs the records an unmap does and one.
static bool unlocksOld(const struct RbTree *regions, const struct RegionMove *move) {
    return move->keepOld && (findRegion(regions, move->from)->flags & REGION_LOCK_FLAGS) != 0;
}

static int allocateMoveRecords(const struct AddressSpace *space, const struct RegionMove *move,
                               struct MoveRecords *records) {
    const struct AddressSpaceMemory *memory = space->memory;
    const struct RbTree *regions = &space->regions;
    bool unlocks = unlocksOld(regions, move);
    bool cutsNew = cutsInTwo(findRegion(regions, move->to), move->to, move->to + move->newSize);
    bool cutsOld = (!move->keepOld || unlocks) &&
                   cutsInTwo(findRegion(regions, move->from), move->from, move->from + move->oldSize);
    *records = (struct MoveRecords){.moved = memory->allocateRegion(memory->context)};
    records->aboveNew = cutsNew ? memory->allocateRegion(memory->context) : nullptr;
    records->aboveOld = cutsOld ? memory->allocateRegion(memory->context) : nullptr;
    records->unlocked = unlocks ? memory->allocateRegion(memory->context) : nullptr;
    if (records->moved == nullptr || (cutsNew && records->aboveNew == nullptr) ||
        (cutsOld && records->aboveOld == nullptr) || (unlocks && records->unlocked == nullptr)) {
        freeMoveRecords(memory, records);
        return -ENOMEM;
    }
    return 0;
}

// The regions as the move leaves them. The old range goes before the new region comes: merged with the old one, the
// new would make a cut no record was had for.
static void moveRegions(struct AddressSpace *space, const struct RegionMove *move, const struct MoveRecords *records) {
    const struct Region *old = findRegion(&space->regions, move->from);
    enum RegionFlags flags = old->flags;
    bool written = old->written;
    const struct SpecialMapping *special = old->special;
    bool unlocks = records->unlocked != nullptr;
    removeRange(space, move->to, move->to + move->newSize, records->aboveNew);
    if ((!move->keepOld || unlocks) && !removeRange(space, move->from, move->from + move->oldSize, records->aboveOld)) {
        // Both ranges in one region, side by side: the first cut was enough.
        freeRecord(space->memory, records->aboveOld);
    }
    if (unlocks) {
        // A region of its own, never written, as Linux's dontunmap_complete after needs_pre_split's cut.
        addRegion(space, move->from, move->from + move->oldSize, flags & ~REGION_LOCK_FLAGS, 0, records->unlocked);
    }
    addRegion(space, move->to, move->to + move->newSize, flags, 0, records->moved);
    struct Region *moved = findRegion(&space->regions, move->to);
    moved->written |= written;
    moved->special = special;
    if (move->keepOld && !unlocks) {
        // Linux's unlink_anon_vmas: a whole region left empty counts as never written.
        struct Region *left = findRegion(&space->regions, move->from);
        if (left->start == move->from && left->end == move->from + move->oldSize) {
            left->written = false;
        }
    }
}

static bool moveIsValid(const struct AddressSpace *space, const struct RegionMove *move, uint64_t size) {
    if (!userRangeIsValid(move->from, move->oldSize) || !userRangeIsValid(move->to, move->newSize) ||
        (move->from < move->to + move->newSize && move->to < move->from + move->oldSize) ||
        (move->keepOld && move->oldSize != move->newSize)) {
        return false;
    }
    if (cutsSpecial(space, move->to) || cutsSpecial(space, move->to + move->newSize) ||
        cutsSpecial(space, move->from) || cutsSpecial(space, move->from + size) ||
        cutsSpecial(space, move->from + move->oldSize)) {
        return false;
    }
    const struct Region *old = findRegion(&space->regions, move->from);
    return old != nullptr && old->start <= move->from && move->from + size <= old->end;
}

static void gatherMoved(void *context, uint64_t first, uint64_t last) {
    gatherAt(context, first, last);
}

int addressSpaceMove(struct AddressSpace *space, const struct RegionMove *move) {
    uint64_t size = move->oldSize < move->newSize ? move->oldSize : move->newSize;
    if (!moveIsValid(space, move, size)) {
        return -EINVAL;
    }
    struct MoveRecords records = {};
    int error = allocateMoveRecords(space, move, &records);
    if (error != 0) {
        return error;
    }
    const struct AddressSpaceMemory *memory = space->memory;
    uint64_t newEnd = move->to + move->newSize;
    const struct Region *there = findRegion(&space->regions, move->to);
    bool replaces = there != nullptr && there->start < newEnd;
    error = pageTablePrepareMove(memory->tables, space->root, move->from, move->to, size);
    if (error != 0) {
        freeMoveRecords(memory, &records);
        // Where a region lies, the tables made stay for its next touch.
        if (!replaces) {
            releaseRange(space, move->to, newEnd);
        }
        return error;
    }
    if (replaces) {
        // Its tables stay: the move was prepared with them.
        releasePages(space, move->to, newEnd, move->to, newEnd, nullptr);
    }
    moveRegions(space, move, &records);
    // Flushed before releaseRange frees a table that changed places.
    struct Gather gather = {.space = space};
    pageTableMove(memory->tables, space->root, move->from, move->to, size, gatherMoved, &gather);
    flushGather(&gather);
    if (!move->keepOld) {
        releaseRange(space, move->from, move->from + move->oldSize);
    }
    return 0;
}

// [start, end) of region cut out with flags, what lies on either side keeping the old ones: a record each side, had
// before anything changes. Linux's __split_vma refuses one at the limit, so two need room for both.
static int cutRegion(struct AddressSpace *space, struct Region *region, uint64_t start, uint64_t end,
                     enum RegionFlags flags) {
    const struct AddressSpaceMemory *memory = space->memory;
    bool leavesBelow = region->start < start;
    bool leavesAbove = end < region->end;
    if (space->regionCount + leavesBelow + leavesAbove > memory->maxMapCount) {
        return -ENOMEM;
    }
    struct Region *piece = memory->allocateRegion(memory->context);
    if (piece == nullptr) {
        return -ENOMEM;
    }
    *piece = (struct Region){.start = start, .end = end, .flags = flags, .written = region->written};
    if (!leavesBelow) {
        setStart(space, region, end);
        insertRegion(space, piece);
        return 0;
    }
    struct Region *upper = nullptr;
    if (leavesAbove) {
        upper = memory->allocateRegion(memory->context);
        if (upper == nullptr) {
            memory->freeRegion(memory->context, piece);
            return -ENOMEM;
        }
        *upper = (struct Region){.start = end, .end = region->end, .flags = region->flags, .written = region->written};
    }
    setEnd(space, region, start);
    insertRegion(space, piece);
    if (upper != nullptr) {
        insertRegion(space, upper);
    }
    return 0;
}

// vma_modify_flags: [start, end) of region given flags, joining a like neighbour it touches (the edge between them
// moved, or the whole region taken in), else cut out.
static int changeFlags(struct AddressSpace *space, struct Region *region, uint64_t start, uint64_t end,
                       enum RegionFlags flags) {
    struct RbNode *belowNode = rbPrevious(&region->node);
    struct Region *below = belowNode != nullptr ? regionOf(belowNode) : nullptr;
    struct Region *above = nextRegion(region);
    bool joinsBelow = below != nullptr && below->end == start && mayJoin(below, flags);
    bool joinsAbove = above != nullptr && above->start == end && mayJoin(above, flags);
    if (region->start == start && region->end == end) {
        countBytes(&space->pageCounts, region->flags, -regionBytes(region));
        countBytes(&space->pageCounts, flags, regionBytes(region));
        region->flags = flags;
        if (joinsAbove) {
            joinRegions(space, region, above);
        }
        if (joinsBelow) {
            joinRegions(space, below, region);
        }
        return 0;
    }
    if (joinsBelow) {
        below->written |= region->written;
        setStart(space, region, end);
        setEnd(space, below, end);
        return 0;
    }
    if (joinsAbove) {
        above->written |= region->written;
        setEnd(space, region, start);
        setStart(space, above, start);
        return 0;
    }
    return cutRegion(space, region, start, end, flags);
}

static void gatherChanged(void *context, uint64_t virtual) {
    gatherAt(context, virtual, virtual);
}

int addressSpaceProtect(struct AddressSpace *space, uint64_t start, uint64_t size, enum RegionFlags flags) {
    if (!userRangeIsValid(start, size) || (flags & ~REGION_FLAGS) != 0) {
        return -EINVAL;
    }
    uint64_t end = start + size;
    struct Region *region = findRegion(&space->regions, start);
    if (region == nullptr || region->start > start || region->end < end || cutsSpecial(space, start) ||
        cutsSpecial(space, end)) {
        return -EINVAL;
    }
    // Read first: the change may free the region's record.
    bool sameAccess = ((region->flags ^ flags) & REGION_ACCESS) == 0;
    int error = changeFlags(space, region, start, end, flags);
    if (error != 0 || sameAccess) {
        return error;
    }
    const struct AddressSpaceMemory *memory = space->memory;
    // Nothing leaves the tables, so only the flush of the gather is used.
    struct Gather gather = {.space = space};
    const struct PageProtection protection = {
        .rights = (flags & REGION_ACCESS) != 0 ? rightsFor(flags) : PAGE_NONE,
        .readOnlyPage = memory->zeroPage,
        .readOnlyRange = memory->kernelImage,
        .changed = gatherChanged,
        .context = &gather,
    };
    // Cannot fail: the range and the rights are valid.
    pageTableProtect(memory->tables, space->root, start, end, &protection);
    flushGather(&gather);
    return 0;
}

int addressSpaceMapRegion(struct AddressSpace *space, uint64_t start, uint64_t size, enum RegionFlags flags) {
    if (!userRangeIsValid(start, size) || (flags & ~REGION_FLAGS) != 0) {
        return -EINVAL;
    }
    const struct AddressSpaceMemory *memory = space->memory;
    if (space->regionCount > memory->maxMapCount) {
        return -ENOMEM;
    }
    struct Region *spare = memory->allocateRegion(memory->context);
    if (spare == nullptr) {
        return -ENOMEM;
    }
    int error = addressSpaceUnmap(space, start, size);
    if (error != 0) {
        memory->freeRegion(memory->context, spare);
        return error;
    }
    // Cannot fail: the range is free and the record had.
    return addRegion(space, start, start + size, flags, 0, spare);
}

// Every record given back children first, as Linux's rbtree_postorder_for_each_entry_safe, so no walk reads a freed
// node: a leaf is cut from its parent, freed, and the walk goes on from the parent. No erase, no rebalancing; O(n).
static void freeRegions(struct AddressSpace *space) {
    const struct AddressSpaceMemory *memory = space->memory;
    struct RbNode *node = space->regions.root;
    while (node != nullptr) {
        if (node->left != nullptr || node->right != nullptr) {
            node = node->left != nullptr ? node->left : node->right;
            continue;
        }
        struct RbNode *parent = rbParent(node);
        if (parent != nullptr) {
            *(parent->left == node ? &parent->left : &parent->right) = nullptr;
        }
        memory->freeRegion(memory->context, regionOf(node));
        node = parent;
    }
    space->regions = (struct RbTree){};
}

static void report(struct AddressSpace *space, enum RefcountResult result) {
    const struct AddressSpaceMemory *memory = space->memory;
    memory->referenceBroken(memory->context, space, refcountProblem(result));
}

static void get(struct AddressSpace *space, struct Refcount *count) {
    enum RefcountResult result = refcountGet(count);
    if (result != REFCOUNT_HELD) {
        report(space, result);
    }
}

// True for the last put; a misuse reported.
static bool putLast(struct AddressSpace *space, struct Refcount *count) {
    enum RefcountResult result = refcountPut(count);
    if (result != REFCOUNT_LAST && result != REFCOUNT_HELD) {
        report(space, result);
    }
    return result == REFCOUNT_LAST;
}

void addressSpaceGet(struct AddressSpace *space) {
    get(space, &space->users);
}

void addressSpaceGrab(struct AddressSpace *space) {
    get(space, &space->references);
}

// Only 4 KiB pages are mapped (addressSpaceMapZeroed, addressSpaceFault), each one page from pages but the kernel's,
// every space's.
static void freeUserPage(void *context, uint64_t physical, uint64_t size) {
    (void)size;
    const struct AddressSpaceMemory *memory = context;
    if (!isKernelsPage(memory, physical)) {
        memory->pages->free(memory->pages->context, physical);
    }
}

// No lock: with no user left nothing else reaches the regions (Linux's exit_mmap takes it for its OOM reaper and
// lockless walkers, which hold only mm_count). The cores leave first, so none points at a table freed after.
void addressSpacePut(struct AddressSpace *space) {
    if (!putLast(space, &space->users)) {
        return;
    }
    const struct AddressSpaceMemory *memory = space->memory;
    memory->leaveCores(memory->context, space);
    freeRegions(space);
    pageTableFreeUserHalf(memory->tables, space->root, freeUserPage, (void *)memory);
    addressSpaceDrop(space);
}

void addressSpaceDrop(struct AddressSpace *space) {
    if (!putLast(space, &space->references)) {
        return;
    }
    const struct AddressSpaceMemory *memory = space->memory;
    pageTableDestroy(memory->tables, space->root);
    memory->free(memory->context, space);
}
