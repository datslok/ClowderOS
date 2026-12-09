// RLIMIT_AS, RLIMIT_DATA and RLIMIT_STACK on a space (addressSpaceMayExpand and its callers), by Linux v6.12's
// may_expand_vm, check_data_rlimit, acct_stack_growth, mprotect_fixup and mremap_to. That every change to a space keeps
// its page counts is fakeSpaceCheckRegions', in every test of one.
#include "lib/errno.h"
#include "mm/brk.h"
#include "mm/mmap.h"
#include "mm/mprotect.h"
#include "mm/mremap.h"
#include "region_pages_helpers.h"

static constexpr uint64_t BASE = 0x30000000;
static constexpr uint64_t THERE = 0x20000000;
static constexpr uint64_t FIXED = MREMAP_MAYMOVE | MREMAP_FIXED;
static constexpr uint64_t READ_WRITE = PROT_READ | PROT_WRITE;

static struct AddressSpace *limitedSpace(uint64_t count, enum RegionFlags flags) {
    struct AddressSpace *space = spaceWith(count, flags);
    space->mmapBase = BASE;
    space->mmapLegacyBase = BASE;
    return space;
}

// The soft limit; Linux rounds it down to pages, so the bytes over change nothing.
static void limitPages(enum LimitedResource resource, uint64_t pages) {
    fakeSpaces.limits[resource].soft = pages * PAGE_SIZE + PAGE_SIZE - 1;
}

static int64_t map(struct AddressSpace *space, uint64_t address, uint64_t count, uint64_t prot, uint64_t flags) {
    const struct MmapRequest request = {
        .address = address, .length = count * PAGE_SIZE, .prot = prot, .flags = flags | MAP_ANONYMOUS};
    uint64_t populate = 0;
    return mmapMap(space, &request, &populate);
}

static int64_t remap(struct AddressSpace *space, uint64_t first, uint64_t oldCount, uint64_t newCount, uint64_t flags,
                     uint64_t to) {
    const struct MremapRequest request = {
        .address = page(first),
        .oldLength = oldCount * PAGE_SIZE,
        .newLength = newCount * PAGE_SIZE,
        .flags = flags,
        .newAddress = to,
    };
    return mremapIgnoringPopulate(space, &request);
}

// Data is private, writable and no stack.
TEST(aSpaceCountsItsPagesAndItsData) {
    struct AddressSpace *space = limitedSpace(4, RW);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, page(10), 2 * PAGE_SIZE, REGION_READ | REGION_EXEC), 0);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, page(20), 3 * PAGE_SIZE, RW | REGION_SHARED), 0);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, page(600), PAGE_SIZE, RW | REGION_GROWS_DOWN), 0);
    CHECK_EQUAL(space->pageCounts.mapped, 10u);
    CHECK_EQUAL(space->pageCounts.data, 4u);
    struct PageCounts part = addressSpaceCountRange(space, page(3), page(21));
    CHECK_EQUAL(part.mapped, 4u);
    CHECK_EQUAL(part.data, 1u);
    finish(space);
}

// What MAP_FIXED replaces is taken off first.
TEST(mmapStopsAtTheAddressSpaceLimit) {
    struct AddressSpace *space = limitedSpace(4, RW);
    limitPages(RLIMIT_AS, 6);
    CHECK_EQUAL(map(space, 0, 3, PROT_NONE, MAP_PRIVATE), (int64_t)-ENOMEM);
    CHECK_EQUAL(map(space, 0, 2, PROT_NONE, MAP_PRIVATE), (int64_t)(BASE - 2 * PAGE_SIZE));
    CHECK_EQUAL(map(space, page(3), 2, READ_WRITE, MAP_PRIVATE | MAP_FIXED), (int64_t)-ENOMEM);
    CHECK_EQUAL(map(space, page(2), 2, READ_WRITE, MAP_PRIVATE | MAP_FIXED), (int64_t)page(2));
    CHECK_EQUAL(space->pageCounts.mapped, 6u);
    finish(space);
}

TEST(mmapStopsAtTheDataLimitForDataAlone) {
    struct AddressSpace *space = limitedSpace(4, RW);
    limitPages(RLIMIT_DATA, 5);
    CHECK_EQUAL(map(space, THERE, 100, PROT_READ, MAP_PRIVATE), (int64_t)THERE);
    CHECK_EQUAL(map(space, 2 * THERE, 100, READ_WRITE, MAP_SHARED), (int64_t)(2 * THERE));
    CHECK_EQUAL(fakeSpaces.dataLimitPasses, 0u);
    CHECK_EQUAL(map(space, 0, 2, READ_WRITE, MAP_PRIVATE), (int64_t)-ENOMEM);
    CHECK_EQUAL(fakeSpaces.dataLimitPasses, 1u);
    CHECK_EQUAL(fakeSpaces.dataBytesPassing, 6 * PAGE_SIZE);
    CHECK_EQUAL(map(space, 0, 1, READ_WRITE, MAP_PRIVATE), (int64_t)(BASE - PAGE_SIZE));
    // ignore_rlimit_data only warns.
    fakeSpaces.memory.ignoreDataLimit = true;
    CHECK_EQUAL(map(space, 0, 1, READ_WRITE, MAP_PRIVATE), (int64_t)(BASE - 2 * PAGE_SIZE));
    CHECK_EQUAL(fakeSpaces.dataLimitPasses, 2u);
    finish(space);
}

// Linux's workaround for Valgrind.
TEST(aSoftDataLimitOfZeroCountsAsTheHardOne) {
    struct AddressSpace *space = limitedSpace(4, RW);
    fakeSpaces.limits[RLIMIT_DATA] = (struct ResourceLimit){.soft = 0, .hard = 5 * PAGE_SIZE};
    CHECK_EQUAL(map(space, 0, 1, READ_WRITE, MAP_PRIVATE), (int64_t)(BASE - PAGE_SIZE));
    CHECK_EQUAL(map(space, 0, 1, READ_WRITE, MAP_PRIVATE), (int64_t)-ENOMEM);
    finish(space);
}

// Refused when the pages become data past the limit, not when the space is already past RLIMIT_AS.
TEST(mprotectStopsAtTheDataLimit) {
    struct AddressSpace *space = limitedSpace(4, REGION_READ);
    limitPages(RLIMIT_DATA, 3);
    CHECK_EQUAL(mprotectIgnoringFaults(space, HERE, 4 * PAGE_SIZE, READ_WRITE), -ENOMEM);
    CHECK_EQUAL(mprotectIgnoringFaults(space, HERE, 3 * PAGE_SIZE, READ_WRITE), 0);
    CHECK_EQUAL(space->pageCounts.data, 3u);
    limitPages(RLIMIT_AS, 2);
    CHECK_EQUAL(mprotectIgnoringFaults(space, page(3), PAGE_SIZE, READ_WRITE), 0);
    CHECK_EQUAL(space->pageCounts.data, 4u);
    CHECK_EQUAL(mprotectIgnoringFaults(space, HERE, 4 * PAGE_SIZE, PROT_READ), 0);
    CHECK_EQUAL(space->pageCounts.data, 0u);
    CHECK_EQUAL(space->pageCounts.mapped, 4u);
    finish(space);
}

TEST(mremapStopsAtTheAddressSpaceLimit) {
    struct AddressSpace *space = limitedSpace(4, RW);
    limitPages(RLIMIT_AS, 5);
    CHECK_EQUAL(remap(space, 0, 4, 6, MREMAP_MAYMOVE, 0), (int64_t)-ENOMEM);
    CHECK_EQUAL(remap(space, 0, 4, 5, 0, 0), (int64_t)HERE);
    // A second block, refused; not where it replaces as much.
    CHECK_EQUAL(remap(space, 0, 1, 1, MREMAP_MAYMOVE | MREMAP_DONTUNMAP, 0), (int64_t)-ENOMEM);
    CHECK_EQUAL(remap(space, 0, 1, 1, FIXED | MREMAP_DONTUNMAP, page(4)), (int64_t)page(4));
    CHECK_EQUAL(space->pageCounts.mapped, 5u);
    CHECK_EQUAL(remap(space, 0, 1, 2, FIXED, page(3)), (int64_t)page(3));
    CHECK_EQUAL(space->pageCounts.mapped, 4u);
    CHECK_EQUAL(remap(space, 1, 1, 3, FIXED, THERE), (int64_t)-ENOMEM);
    // Nothing added is never refused, even past the limit.
    limitPages(RLIMIT_AS, 1);
    CHECK_EQUAL(remap(space, 1, 2, 1, FIXED, THERE), (int64_t)THERE);
    CHECK_EQUAL(remap(space, 3, 1, 1, FIXED, THERE + PAGE_SIZE), (int64_t)(THERE + PAGE_SIZE));
    finish(space);
}

TEST(mremapStopsAtTheDataLimit) {
    struct AddressSpace *space = limitedSpace(4, RW);
    limitPages(RLIMIT_DATA, 4);
    CHECK_EQUAL(remap(space, 0, 4, 5, MREMAP_MAYMOVE, 0), (int64_t)-ENOMEM);
    CHECK_EQUAL(remap(space, 0, 1, 2, FIXED, THERE), (int64_t)-ENOMEM);
    // Two pages of data replaced, one more than the block had.
    CHECK_EQUAL(remap(space, 0, 1, 2, FIXED, page(2)), (int64_t)page(2));
    CHECK_EQUAL(space->pageCounts.data, 3u);
    finish(space);
}

// In bytes, the program's data counted with the heap, and asked before anything else: a shrink too.
TEST(brkStopsAtTheDataLimitInBytes) {
    struct AddressSpace *space = limitedSpace(4, REGION_READ);
    uint64_t start = page(8);
    space->startBrk = start;
    space->brk = start;
    space->startData = 0x1000;
    space->endData = 0x1064;
    fakeSpaces.limits[RLIMIT_DATA].soft = PAGE_SIZE + 100;
    CHECK_EQUAL(brkChange(space, start + PAGE_SIZE + 1), start);
    CHECK_EQUAL(brkChange(space, start + PAGE_SIZE), start + PAGE_SIZE);
    fakeSpaces.limits[RLIMIT_DATA].soft = 110;
    CHECK_EQUAL(brkChange(space, start + 11), start + PAGE_SIZE);
    CHECK_EQUAL(brkChange(space, start + 10), start + 10);
    finish(space);
}

// The whole space's pages too: the bss leaves the heap no room.
TEST(brkStopsAtTheLimitsInPages) {
    struct AddressSpace *space = limitedSpace(4, RW);
    uint64_t start = page(8);
    space->startBrk = start;
    space->brk = start;
    limitPages(RLIMIT_DATA, 4);
    CHECK_EQUAL(brkChange(space, start + PAGE_SIZE), start);
    limitPages(RLIMIT_DATA, 5);
    limitPages(RLIMIT_AS, 4);
    CHECK_EQUAL(brkChange(space, start + PAGE_SIZE), start);
    limitPages(RLIMIT_AS, 5);
    CHECK_EQUAL(brkChange(space, start + PAGE_SIZE), start + PAGE_SIZE);
    finish(space);
}

// The process's limit at each growth, then RLIMIT_AS, then the overcommit guess; a stack is no data.
TEST(aStackGrowsWithinTheLimitsOfTheMoment) {
    struct AddressSpace *space = limitedSpace(1, RW | REGION_GROWS_DOWN);
    fakeSpaces.limits[RLIMIT_DATA] = (struct ResourceLimit){};
    fakeSpaces.limits[RLIMIT_STACK].soft = 4 * PAGE_SIZE;
    CHECK(!addressSpaceGrowStack(space, HERE - 4 * PAGE_SIZE));
    CHECK(addressSpaceGrowStack(space, HERE - 3 * PAGE_SIZE));
    fakeSpaces.limits[RLIMIT_STACK].soft = RLIM_INFINITY;
    limitPages(RLIMIT_AS, 5);
    CHECK(!addressSpaceGrowStack(space, HERE - 5 * PAGE_SIZE));
    CHECK(addressSpaceGrowStack(space, HERE - 4 * PAGE_SIZE));
    limitPages(RLIMIT_AS, 1000);
    fakeSpaces.ramPages = 8;
    CHECK(!addressSpaceGrowStack(space, HERE - 13 * PAGE_SIZE));
    CHECK(addressSpaceGrowStack(space, HERE - 12 * PAGE_SIZE));
    CHECK_EQUAL(space->pageCounts.mapped, 13u);
    CHECK_EQUAL(space->pageCounts.data, 0u);
    finish(space);
}
