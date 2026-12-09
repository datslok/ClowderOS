#include "address_space_helpers.h"

#include "arch/paging.h"
#include "test.h"

#include <string.h>

struct FakeSpaces fakeSpaces;

static struct AddressSpace *allocateSpace(void *context) {
    (void)context;
    if (fakeSpaces.failing || fakeSpaces.made == sizeof fakeSpaces.spaces / sizeof fakeSpaces.spaces[0]) {
        return nullptr;
    }
    struct AddressSpace *space = &fakeSpaces.spaces[fakeSpaces.made];
    memset(space, 0, sizeof *space);
    memset(fakeSpaces.cores[fakeSpaces.made], 0, sizeof fakeSpaces.cores[0]);
    space->cores = fakeSpaces.cores[fakeSpaces.made++];
    return space;
}

static void leaveCores(void *, struct AddressSpace *space) {
    fakeSpaces.leaveCalls++;
    fakeSpaces.left = space;
    fakeSpaces.freedAtLeave = fakeSpaces.physical.freedCount;
    fakeSpaces.regionsFreedAtLeave = fakeSpaces.regionsFreed;
}

static void freeSpace(void *context, struct AddressSpace *space) {
    (void)context;
    (void)space;
    fakeSpaces.freed++;
}

static struct Region *allocateRegion(void *context) {
    (void)context;
    if (fakeSpaces.regionsMade == fakeSpaces.regionsMost) {
        return nullptr;
    }
    memset(&fakeSpaces.regions[fakeSpaces.regionsMade], 0xa5, sizeof fakeSpaces.regions[0]);
    return &fakeSpaces.regions[fakeSpaces.regionsMade++];
}

static void freeRegion(void *context, struct Region *region) {
    (void)context;
    REQUIRE(region >= fakeSpaces.regions && region < fakeSpaces.regions + fakeSpaces.regionsMade);
    // Poisoned, so a walk reading a freed record goes astray.
    memset(region, 0x5a, sizeof *region);
    fakeSpaces.regionsFreed++;
}

static void referenceBroken(void *context, struct AddressSpace *space, const char *what) {
    (void)context;
    (void)space;
    fakeSpaces.problem = what;
}

// The generation must be raised before the flush (mm/address_space.h).
static void flush(void *, struct AddressSpace *space, uint64_t generation, uint64_t start, uint64_t pages,
                  bool freedTables) {
    CHECK(generation != 0);
    CHECK_EQUAL(space->tlbGeneration, generation);
    if (freedTables) {
        fakeSpaces.tableFlushes++;
        fakeSpaces.freedAtTableFlush = fakeSpaces.physical.freedCount;
    }
    for (uint64_t page = 0; page < pages; page++) {
        fakeSpaces.flushed[fakeSpaces.flushCount++ % FAKE_SPACE_FLUSHES] = start + page * PAGE_SIZE;
    }
    fakeSpaces.flushAllCount += pages == 0;
}

static uint64_t totalPages(void *context) {
    (void)context;
    return fakeSpaces.ramPages;
}

static uint64_t randomWord(void *context) {
    (void)context;
    fakeSpaces.randomDraws++;
    return fakeSpaces.randomWord;
}

static struct ResourceLimit runningLimit(void *, enum LimitedResource resource) {
    return fakeSpaces.limits[resource];
}

static void dataLimitPassed(void *, uint64_t dataBytes, uint64_t) {
    fakeSpaces.dataLimitPasses++;
    fakeSpaces.dataBytesPassing = dataBytes;
}

void fakeSpacesStart(size_t most) {
    fakePhysicalInit(&fakeSpaces.physical, most);
    fakeSpaces.tables = fakePhysicalMemory(&fakeSpaces.physical);
    uint64_t zeroPage = 0;
    REQUIRE_EQUAL(fakeSpaces.tables.allocate(fakeSpaces.tables.context, &zeroPage), 0);
    fakeSpaces.flushCount = 0;
    fakeSpaces.flushAllCount = 0;
    fakeSpaces.tableFlushes = 0;
    fakeSpaces.freedAtTableFlush = 0;
    REQUIRE_EQUAL(pageTableCreate(&fakeSpaces.tables, &fakeSpaces.kernelRoot), 0);
    REQUIRE_EQUAL(pageTableMap(&fakeSpaces.tables, fakeSpaces.kernelRoot, FAKE_SPACE_KERNEL_VIRTUAL, 0x80000000,
                               PAGE_SIZE, PAGE_WRITE, PAGE_SIZE),
                  0);
    fakeSpaces.made = 0;
    fakeSpaces.freed = 0;
    fakeSpaces.failing = false;
    fakeSpaces.problem = nullptr;
    fakeSpaces.regionsMade = 0;
    fakeSpaces.regionsFreed = 0;
    fakeSpaces.regionsMost = FAKE_SPACE_REGIONS;
    fakeSpaces.ramPages = FAKE_SPACE_RAM_PAGES;
    fakeSpaces.randomWord = 0;
    fakeSpaces.randomDraws = 0;
    for (size_t resource = 0; resource < RLIM_NLIMITS; resource++) {
        fakeSpaces.limits[resource] = (struct ResourceLimit){.soft = RLIM_INFINITY, .hard = RLIM_INFINITY};
    }
    fakeSpaces.limits[RLIMIT_STACK].soft = STACK_LIMIT_DEFAULT;
    fakeSpaces.dataLimitPasses = 0;
    fakeSpaces.leaveCalls = 0;
    fakeSpaces.left = nullptr;
    fakeSpaces.memory = (struct AddressSpaceMemory){
        .tables = &fakeSpaces.tables,
        .pages = &fakeSpaces.tables,
        .kernelRoot = fakeSpaces.kernelRoot,
        .allocate = allocateSpace,
        .free = freeSpace,
        .allocateRegion = allocateRegion,
        .freeRegion = freeRegion,
        .referenceBroken = referenceBroken,
        .zeroPage = zeroPage,
        .flush = flush,
        .leaveCores = leaveCores,
        .stackGuardGap = FAKE_SPACE_GUARD_GAP,
        .mmapMinAddress = FAKE_SPACE_MMAP_MIN,
        .maxMapCount = FAKE_SPACE_MAX_MAP_COUNT,
        .totalPages = totalPages,
        .random = randomWord,
        .limit = runningLimit,
        .dataLimitPassed = dataLimitPassed,
        .context = nullptr,
    };
}

struct AddressSpace *fakeSpaceCreate(void) {
    struct AddressSpace *space = nullptr;
    REQUIRE_EQUAL(addressSpaceCreate(&fakeSpaces.memory, &space), 0);
    REQUIRE(space != nullptr);
    return space;
}

struct PageTranslation fakeSpaceTranslate(const struct AddressSpace *space, uint64_t virtual) {
    struct PageTranslation translation = {};
    REQUIRE_EQUAL(pageTableTranslate(&fakeSpaces.tables, space->root, virtual, &translation), 0);
    return translation;
}

unsigned char *fakeSpaceByte(const struct AddressSpace *space, uint64_t virtual) {
    struct PageTranslation translation = fakeSpaceTranslate(space, virtual);
    return (unsigned char *)fakeSpaces.tables.reach(fakeSpaces.tables.context,
                                                    translation.physical & ~(PAGE_SIZE - 1)) +
           virtual % PAGE_SIZE;
}

static const struct Region *regionOf(const struct RbNode *node) {
    return RB_ENTRY(node, const struct Region, node);
}

// The free room before a region, as Linux's vma_compute_gap: from the end of the one below to the start, less a
// stack's guard gap.
uint64_t fakeSpaceGapBefore(const struct Region *region) {
    uint64_t start = region->start;
    if ((region->flags & REGION_GROWS_DOWN) != 0) {
        start = start > FAKE_SPACE_GUARD_GAP ? start - FAKE_SPACE_GUARD_GAP : 0;
    }
    return start > region->previousEnd ? start - region->previousEnd : 0;
}

static uint64_t checkSubtree(const struct RbNode *node) {
    if (node == nullptr) {
        return 0;
    }
    uint64_t largest = fakeSpaceGapBefore(regionOf(node));
    uint64_t left = checkSubtree(node->left);
    uint64_t right = checkSubtree(node->right);
    largest = left > largest ? left : largest;
    largest = right > largest ? right : largest;
    CHECK_EQUAL(regionOf(node)->largestGap, largest);
    return largest;
}

// Every region above the last, knowing where the one below ends; each node's largest gap its subtree's; the count
// right, and the pages counted as each change left them (Linux's total_vm and data_vm). Returns the count.
// The pages of region the space holds by its tables: those mapped, but the zero page.
static uint64_t pagesHeldIn(const struct AddressSpace *space, const struct Region *region) {
    uint64_t held = 0;
    for (uint64_t virtual = region->start; virtual < region->end; virtual += PAGE_SIZE) {
        struct PageTranslation translation = {};
        held += pageTableTranslate(&fakeSpaces.tables, space->root, virtual, &translation) == 0 &&
                translation.physical != fakeSpaces.memory.zeroPage;
    }
    return held;
}

// heldPages against the tables. Not for a space too large to walk, nor with PROT_NONE pages, held but not translated.
static void checkHeldPages(const struct AddressSpace *space) {
    static constexpr uint64_t WALK_MOST = 4096;
    uint64_t held = 0;
    for (const struct RbNode *node = rbFirst(&space->regions); node != nullptr; node = rbNext(node)) {
        const struct Region *region = regionOf(node);
        if ((region->flags & REGION_ACCESS) == 0 || (region->end - region->start) / PAGE_SIZE > WALK_MOST) {
            return;
        }
        held += pagesHeldIn(space, region);
    }
    CHECK_EQUAL(space->heldPages, held);
}

size_t fakeSpaceCheckRegions(const struct AddressSpace *space) {
    uint64_t end = 0;
    size_t count = 0;
    struct PageCounts pages = {};
    for (const struct RbNode *node = rbFirst(&space->regions); node != nullptr; node = rbNext(node)) {
        const struct Region *region = regionOf(node);
        CHECK(region->start >= end && region->end > region->start);
        CHECK_EQUAL(region->previousEnd, end);
        end = region->end;
        count++;
        uint64_t size = (region->end - region->start) / PAGE_SIZE;
        bool data = (region->flags & REGION_WRITE) != 0 && (region->flags & (REGION_SHARED | REGION_GROWS_DOWN)) == 0;
        pages.mapped += size;
        pages.data += data ? size : 0;
        pages.locked += (region->flags & REGION_LOCKED) != 0 ? size : 0;
    }
    CHECK_EQUAL(space->pageCounts.mapped, pages.mapped);
    CHECK_EQUAL(space->pageCounts.data, pages.data);
    CHECK_EQUAL(space->pageCounts.locked, pages.locked);
    CHECK_EQUAL(space->regionCount, (uint64_t)count);
    checkSubtree(space->regions.root);
    checkHeldPages(space);
    return count;
}

void fakeSpaceCheckRegion(const struct AddressSpace *space, uint64_t address, uint64_t start, uint64_t end,
                          enum RegionFlags flags) {
    const struct Region *region = addressSpaceFindRegion(space, address);
    REQUIRE(region != nullptr);
    CHECK_EQUAL(region->start, start);
    CHECK_EQUAL(region->end, end);
    CHECK_EQUAL((uint64_t)region->flags, (uint64_t)flags);
}
