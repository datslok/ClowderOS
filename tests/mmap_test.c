// mmap(2) and munmap(2) for anonymous memory (mm/mmap.h), by Linux v6.12's sys_mmap, ksys_mmap_pgoff, do_mmap,
// __get_unmapped_area, arch_get_unmapped_area(_topdown), mmap_region, __vm_enough_memory, __mm_populate and
// do_vmi_munmap, and the man page mmap(2).
#include "address_space_helpers.h"
#include "arch/paging.h"
#include "lib/errno.h"
#include "mm/mmap.h"
#include "test.h"

static constexpr uint64_t BASE = 0x7f0000000000;
// __TASK_UNMAPPED_BASE: a third of user space, page-aligned.
static constexpr uint64_t LEGACY_BASE = 0x2aaaaaaab000;
static constexpr uint64_t HINT = 0x10000000;
static constexpr uint64_t FOUR_GIB = 1ull << 32;
static constexpr uint64_t READ_WRITE = PROT_READ | PROT_WRITE;
static constexpr uint64_t PRIVATE = MAP_PRIVATE | MAP_ANONYMOUS;
// A private writable mapping, charged.
static constexpr enum RegionFlags RW = REGION_READ | REGION_WRITE | REGION_ACCOUNT;
static constexpr uint64_t WRITE_FAULT = PAGE_FAULT_WRITE | PAGE_FAULT_USER;

static struct AddressSpace *mmapSpace(void) {
    fakeSpacesStart(FAKE_PHYSICAL_PAGES);
    struct AddressSpace *space = fakeSpaceCreate();
    space->mmapBase = BASE;
    space->mmapLegacyBase = LEGACY_BASE;
    return space;
}

static int64_t mapFull(struct AddressSpace *space, uint64_t address, uint64_t length, uint64_t prot, uint64_t flags,
                       uint64_t offset, uint64_t *populate) {
    const struct MmapRequest request = {
        .address = address,
        .length = length,
        .prot = prot,
        .flags = flags,
        .fd = UINT64_MAX,
        .offset = offset,
    };
    return mmapMap(space, &request, populate);
}

static int64_t mapAt(struct AddressSpace *space, uint64_t address, uint64_t length, uint64_t prot, uint64_t flags) {
    uint64_t populate = 0;
    return mapFull(space, address, length, prot, flags, 0, &populate);
}

static bool isMapped(const struct AddressSpace *space, uint64_t virtual) {
    struct PageTranslation translation = {};
    return pageTableTranslate(&fakeSpaces.tables, space->root, virtual, &translation) == 0;
}

TEST(mmapSearchesDownFromTheBaseAndMergesLikeNeighbours) {
    struct AddressSpace *space = mmapSpace();
    uint64_t populate = 1;
    CHECK_EQUAL(mapFull(space, 0, 2 * PAGE_SIZE, READ_WRITE, PRIVATE, 0, &populate), (int64_t)(BASE - 2 * PAGE_SIZE));
    CHECK_EQUAL(populate, 0);
    // One byte takes a page, just below, merged with the first.
    CHECK_EQUAL(mapAt(space, 0, 1, READ_WRITE, PRIVATE), (int64_t)(BASE - 3 * PAGE_SIZE));
    CHECK_EQUAL(space->regionCount, 1);
    fakeSpaceCheckRegion(space, BASE - 1, BASE - 3 * PAGE_SIZE, BASE, RW);
    // Nothing is mapped until touched.
    CHECK(!isMapped(space, BASE - PAGE_SIZE));
    addressSpacePut(space);
}

TEST(mmapTakesAFreeHintRoundedToAPageAndToTheMinimum) {
    struct AddressSpace *space = mmapSpace();
    CHECK_EQUAL(mapAt(space, HINT, PAGE_SIZE, READ_WRITE, PRIVATE), (int64_t)HINT);
    CHECK_EQUAL(mapAt(space, 2 * HINT + 0x123, PAGE_SIZE, READ_WRITE, PRIVATE), (int64_t)(2 * HINT));
    // round_hint_to_min: a hint below mmap_min_addr moves up to it.
    CHECK_EQUAL(mapAt(space, 0x1000, PAGE_SIZE, READ_WRITE, PRIVATE), (int64_t)FAKE_SPACE_MMAP_MIN);
    addressSpacePut(space);
}

TEST(mmapSearchesWhenTheHintIsTakenOrPastUserSpace) {
    struct AddressSpace *space = mmapSpace();
    CHECK_EQUAL(mapAt(space, HINT, 4 * PAGE_SIZE, READ_WRITE, PRIVATE), (int64_t)HINT);
    CHECK_EQUAL(mapAt(space, HINT + 2 * PAGE_SIZE, PAGE_SIZE, READ_WRITE, PRIVATE), (int64_t)(BASE - PAGE_SIZE));
    // mmap_address_hint_valid: TASK_SIZE - len < addr.
    CHECK_EQUAL(mapAt(space, MMAP_TASK_SIZE - PAGE_SIZE, 2 * PAGE_SIZE, PROT_READ, PRIVATE),
                (int64_t)(BASE - 3 * PAGE_SIZE));
    addressSpacePut(space);
}

TEST(mmapHintKeepsOutOfAStacksGuardGap) {
    struct AddressSpace *space = mmapSpace();
    uint64_t stack = 0x40000000;
    REQUIRE_EQUAL(addressSpaceAddRegion(space, stack, 4 * PAGE_SIZE, RW | REGION_GROWS_DOWN), 0);
    CHECK_EQUAL(mapAt(space, stack - 2 * PAGE_SIZE, PAGE_SIZE, READ_WRITE, PRIVATE), (int64_t)(BASE - PAGE_SIZE));
    // Ending right where the guard gap starts fits.
    uint64_t below = stack - FAKE_SPACE_GUARD_GAP - PAGE_SIZE;
    CHECK_EQUAL(mapAt(space, below, PAGE_SIZE, READ_WRITE, PRIVATE), (int64_t)below);
    addressSpacePut(space);
}

TEST(mmapFallsBackToBottomUpFromTheLegacyBase) {
    struct AddressSpace *space = mmapSpace();
    // Below a base of 1 MiB the top-down search has 960 KiB: too little for 1 MiB.
    space->mmapBase = 0x100000;
    CHECK_EQUAL(mapAt(space, 0, 0x100000, READ_WRITE, PRIVATE), (int64_t)LEGACY_BASE);
    addressSpacePut(space);
}

TEST(mmapAbove4GibSearchesFromThere) {
    struct AddressSpace *space = mmapSpace();
    space->mmapBase = FOUR_GIB + PAGE_SIZE;
    CHECK_EQUAL(mapAt(space, 0, 2 * PAGE_SIZE, READ_WRITE, PRIVATE), (int64_t)(FOUR_GIB - PAGE_SIZE));
    // Nothing between 4 GiB and the base: the bottom-up fallback.
    CHECK_EQUAL(mapAt(space, 0, PAGE_SIZE, READ_WRITE, PRIVATE | MAP_ABOVE4G), (int64_t)LEGACY_BASE);
    addressSpacePut(space);
}

TEST(map32BitSearchesUpBetweenOneAndTwoGib) {
    struct AddressSpace *space = mmapSpace();
    uint64_t flags = PRIVATE | MAP_32BIT;
    CHECK_EQUAL(mapAt(space, 0, 2 * PAGE_SIZE, READ_WRITE, flags), (int64_t)MMAP_32BIT_START);
    CHECK_EQUAL(mapAt(space, 0, 2 * PAGE_SIZE, READ_WRITE, flags), (int64_t)(MMAP_32BIT_START + 2 * PAGE_SIZE));
    CHECK_EQUAL(mapAt(space, 0x50000000, PAGE_SIZE, READ_WRITE, flags), 0x50000000);
    // A hint past 2 GiB less the length is not taken.
    CHECK_EQUAL(mapAt(space, 0x90000000, PAGE_SIZE, READ_WRITE, flags), (int64_t)(MMAP_32BIT_START + 4 * PAGE_SIZE));
    // A space without randomization draws nothing.
    CHECK_EQUAL(fakeSpaces.randomDraws, 0);
    addressSpacePut(space);
}

TEST(map32BitStartsAtARandomPageInARandomizedSpace) {
    struct AddressSpace *space = mmapSpace();
    space->randomize = true;
    fakeSpaces.randomWord = 8192 + 5;
    // Only MAP_32BIT draws.
    CHECK_EQUAL(mapAt(space, 0, PAGE_SIZE, READ_WRITE, PRIVATE), (int64_t)(BASE - PAGE_SIZE));
    CHECK_EQUAL(fakeSpaces.randomDraws, 0);
    // randomize_page(1 GiB, 32 MiB): 8192 pages to pick from.
    CHECK_EQUAL(mapAt(space, 0, PAGE_SIZE, READ_WRITE, PRIVATE | MAP_32BIT),
                (int64_t)(MMAP_32BIT_START + 5 * PAGE_SIZE));
    CHECK_EQUAL(fakeSpaces.randomDraws, 1);
    addressSpacePut(space);
}

TEST(map32BitWithNoRoomIsOutOfMemory) {
    struct AddressSpace *space = mmapSpace();
    REQUIRE_EQUAL(addressSpaceAddRegion(space, MMAP_32BIT_START, MMAP_32BIT_END - MMAP_32BIT_START, RW), 0);
    CHECK_EQUAL(mapAt(space, 0, PAGE_SIZE, READ_WRITE, PRIVATE | MAP_32BIT), -ENOMEM);
    addressSpacePut(space);
}

TEST(mmapFixedReplacesWhatWasThere) {
    struct AddressSpace *space = mmapSpace();
    REQUIRE_EQUAL(mapAt(space, HINT, 4 * PAGE_SIZE, READ_WRITE, PRIVATE), (int64_t)HINT);
    REQUIRE_EQUAL(addressSpaceFault(space, HINT + PAGE_SIZE, WRITE_FAULT), FAULT_HANDLED);
    CHECK_EQUAL(mapAt(space, HINT + PAGE_SIZE, PAGE_SIZE, PROT_READ, PRIVATE | MAP_FIXED), (int64_t)(HINT + PAGE_SIZE));
    CHECK_EQUAL(space->regionCount, 3);
    fakeSpaceCheckRegion(space, HINT, HINT, HINT + PAGE_SIZE, RW);
    fakeSpaceCheckRegion(space, HINT + PAGE_SIZE, HINT + PAGE_SIZE, HINT + 2 * PAGE_SIZE, REGION_READ);
    fakeSpaceCheckRegion(space, HINT + 2 * PAGE_SIZE, HINT + 2 * PAGE_SIZE, HINT + 4 * PAGE_SIZE, RW);
    // The old page went with the old mapping: the new one starts zeroed.
    CHECK(!isMapped(space, HINT + PAGE_SIZE));
    // The same rights again: the three join.
    CHECK_EQUAL(mapAt(space, HINT + PAGE_SIZE, PAGE_SIZE, READ_WRITE, PRIVATE | MAP_FIXED),
                (int64_t)(HINT + PAGE_SIZE));
    CHECK_EQUAL(space->regionCount, 1);
    fakeSpaceCheckRegion(space, HINT, HINT, HINT + 4 * PAGE_SIZE, RW);
    // The record had for the new region went back when it merged.
    CHECK_EQUAL(fakeSpaces.regionsMade - fakeSpaces.regionsFreed, 1);
    addressSpacePut(space);
}

TEST(mmapFixedThatCannotCutChangesNothing) {
    struct AddressSpace *space = mmapSpace();
    REQUIRE_EQUAL(mapAt(space, HINT, 4 * PAGE_SIZE, READ_WRITE, PRIVATE), (int64_t)HINT);
    REQUIRE_EQUAL(addressSpaceFault(space, HINT + PAGE_SIZE, WRITE_FAULT), FAULT_HANDLED);
    // At max_map_count a cut in two is refused; then with no record left.
    fakeSpaces.memory.maxMapCount = 1;
    CHECK_EQUAL(mapAt(space, HINT + PAGE_SIZE, PAGE_SIZE, PROT_READ, PRIVATE | MAP_FIXED), -ENOMEM);
    fakeSpaces.memory.maxMapCount = FAKE_SPACE_MAX_MAP_COUNT;
    fakeSpaces.regionsMost = fakeSpaces.regionsMade;
    CHECK_EQUAL(mapAt(space, HINT + PAGE_SIZE, PAGE_SIZE, PROT_READ, PRIVATE | MAP_FIXED), -ENOMEM);
    // Over the whole region no cut is needed, but the new one has no record: the old one stays.
    CHECK_EQUAL(mapAt(space, HINT, 4 * PAGE_SIZE, PROT_READ, PRIVATE | MAP_FIXED), -ENOMEM);
    CHECK_EQUAL(space->regionCount, 1);
    fakeSpaceCheckRegion(space, HINT, HINT, HINT + 4 * PAGE_SIZE, RW);
    CHECK(isMapped(space, HINT + PAGE_SIZE));
    CHECK_EQUAL(fakeSpaces.regionsMade - fakeSpaces.regionsFreed, 1);
    addressSpacePut(space);
}

TEST(mmapFixedChecksItsAddress) {
    struct AddressSpace *space = mmapSpace();
    uint64_t fixed = PRIVATE | MAP_FIXED;
    CHECK_EQUAL(mapAt(space, HINT + 1, PAGE_SIZE, READ_WRITE, fixed), -EINVAL);
    CHECK_EQUAL(mapAt(space, MMAP_TASK_SIZE - PAGE_SIZE, 2 * PAGE_SIZE, READ_WRITE, fixed), -ENOMEM);
    // Read-only, so the overcommit guess does not refuse it first.
    CHECK_EQUAL(mapAt(space, HINT, MMAP_TASK_SIZE + PAGE_SIZE, PROT_READ, fixed), -ENOMEM);
    CHECK_EQUAL(mapAt(space, HINT, UINT64_MAX, READ_WRITE, fixed), -ENOMEM);
    // An address off a page is refused before a region there is seen.
    REQUIRE_EQUAL(mapAt(space, HINT, PAGE_SIZE, READ_WRITE, PRIVATE), (int64_t)HINT);
    CHECK_EQUAL(mapAt(space, HINT + 1, PAGE_SIZE, READ_WRITE, PRIVATE | MAP_FIXED_NOREPLACE), -EINVAL);
    // cap_mmap_addr without CAP_SYS_RAWIO.
    CHECK_EQUAL(mapAt(space, 0x1000, PAGE_SIZE, READ_WRITE, fixed), -EPERM);
    CHECK_EQUAL(mapAt(space, 0, PAGE_SIZE, READ_WRITE, fixed), -EPERM);
    CHECK_EQUAL(mapAt(space, MMAP_TASK_SIZE - PAGE_SIZE, PAGE_SIZE, READ_WRITE, fixed),
                (int64_t)(MMAP_TASK_SIZE - PAGE_SIZE));
    CHECK_EQUAL(space->regionCount, 2);
    addressSpacePut(space);
}

TEST(mmapFixedNoReplaceRefusesARegion) {
    struct AddressSpace *space = mmapSpace();
    REQUIRE_EQUAL(mapAt(space, HINT, 2 * PAGE_SIZE, READ_WRITE, PRIVATE), (int64_t)HINT);
    uint64_t flags = PRIVATE | MAP_FIXED_NOREPLACE;
    CHECK_EQUAL(mapAt(space, HINT + PAGE_SIZE, PAGE_SIZE, PROT_READ, flags), -EEXIST);
    // A region starting inside the range.
    CHECK_EQUAL(mapAt(space, HINT - PAGE_SIZE, 2 * PAGE_SIZE, PROT_READ, flags), -EEXIST);
    fakeSpaceCheckRegion(space, HINT, HINT, HINT + 2 * PAGE_SIZE, RW);
    CHECK_EQUAL(mapAt(space, HINT + 2 * PAGE_SIZE, PAGE_SIZE, READ_WRITE, flags), (int64_t)(HINT + 2 * PAGE_SIZE));
    fakeSpaceCheckRegion(space, HINT, HINT, HINT + 3 * PAGE_SIZE, RW);
    addressSpacePut(space);
}

TEST(mmapChecksTheOffsetThenTheFileThenHugePages) {
    struct AddressSpace *space = mmapSpace();
    uint64_t populate = 0;
    CHECK_EQUAL(mapFull(space, 0, PAGE_SIZE, READ_WRITE, MAP_PRIVATE, 0x123, &populate), -EINVAL);
    CHECK_EQUAL(mapAt(space, 0, PAGE_SIZE, READ_WRITE, MAP_PRIVATE), -EBADF);
    // hstate_sizelog: the default size or 2 MiB, whose pool is empty; any other size is unknown.
    uint64_t huge = PRIVATE | MAP_HUGETLB;
    CHECK_EQUAL(mapAt(space, 0, PAGE_SIZE, READ_WRITE, huge), -ENOMEM);
    CHECK_EQUAL(mapAt(space, 0, PAGE_SIZE, READ_WRITE, huge | 21ull << MAP_HUGE_SHIFT), -ENOMEM);
    CHECK_EQUAL(mapAt(space, 0, PAGE_SIZE, READ_WRITE, huge | 30ull << MAP_HUGE_SHIFT), -EINVAL);
    CHECK_EQUAL(mapAt(space, 0, PAGE_SIZE, READ_WRITE, huge | 12ull << MAP_HUGE_SHIFT), -EINVAL);
    CHECK_EQUAL(space->regionCount, 0);
    addressSpacePut(space);
}

TEST(mmapChecksTheLengthAndTheRegionCount) {
    struct AddressSpace *space = mmapSpace();
    CHECK_EQUAL(mapAt(space, 0, 0, READ_WRITE, PRIVATE), -EINVAL);
    // PAGE_ALIGN wraps to 0.
    CHECK_EQUAL(mapAt(space, 0, UINT64_MAX, READ_WRITE, PRIVATE), -ENOMEM);
    CHECK_EQUAL(mapAt(space, 0, MMAP_TASK_SIZE + PAGE_SIZE, READ_WRITE, PRIVATE), -ENOMEM);
    // do_mmap: map_count > sysctl_max_map_count.
    fakeSpaces.memory.maxMapCount = 2;
    for (uint64_t index = 0; index < 3; index++) {
        REQUIRE_EQUAL(mapAt(space, HINT + 2 * index * PAGE_SIZE, PAGE_SIZE, READ_WRITE, PRIVATE),
                      (int64_t)(HINT + 2 * index * PAGE_SIZE));
    }
    CHECK_EQUAL(mapAt(space, 0, PAGE_SIZE, READ_WRITE, PRIVATE), -ENOMEM);
    addressSpacePut(space);
}

TEST(mmapRefusesUnknownMappingTypes) {
    struct AddressSpace *space = mmapSpace();
    // MAP_SHARED_VALIDATE is for files: anonymous memory takes shared, private or droppable.
    CHECK_EQUAL(mapAt(space, 0, PAGE_SIZE, READ_WRITE, MAP_ANONYMOUS), -EINVAL);
    CHECK_EQUAL(mapAt(space, 0, PAGE_SIZE, READ_WRITE, MAP_ANONYMOUS | MAP_SHARED_VALIDATE), -EINVAL);
    CHECK_EQUAL(mapAt(space, 0, PAGE_SIZE, READ_WRITE, MAP_ANONYMOUS | MAP_SHARED | MAP_GROWSDOWN), -EINVAL);
    CHECK_EQUAL(mapAt(space, 0, PAGE_SIZE, READ_WRITE, MAP_ANONYMOUS | MAP_DROPPABLE | MAP_GROWSDOWN), -EINVAL);
    CHECK_EQUAL(mapAt(space, 0, PAGE_SIZE, READ_WRITE, MAP_ANONYMOUS | MAP_DROPPABLE | MAP_LOCKED), -EINVAL);
    CHECK_EQUAL(space->regionCount, 0);
    CHECK_EQUAL(mapAt(space, HINT, PAGE_SIZE, READ_WRITE, MAP_ANONYMOUS | MAP_SHARED), (int64_t)HINT);
    fakeSpaceCheckRegion(space, HINT, HINT, HINT + PAGE_SIZE, REGION_READ | REGION_WRITE | REGION_SHARED);
    CHECK_EQUAL(mapAt(space, 2 * HINT, PAGE_SIZE, READ_WRITE, MAP_ANONYMOUS | MAP_DROPPABLE), (int64_t)(2 * HINT));
    // VM_DROPPABLE is bit 40; never charged, dumped or kept by a fork's child.
    fakeSpaceCheckRegion(space, 2 * HINT, 2 * HINT, 2 * HINT + PAGE_SIZE,
                         REGION_READ | REGION_WRITE | (enum RegionFlags)(1ull << 40) | REGION_NO_RESERVE |
                             REGION_WIPE_ON_FORK | REGION_DONT_DUMP);
    addressSpacePut(space);
}

TEST(mmapGivesRegionsTheRightsAsked) {
    struct AddressSpace *space = mmapSpace();
    CHECK_EQUAL(mapAt(space, HINT, PAGE_SIZE, 0, PRIVATE), (int64_t)HINT);
    fakeSpaceCheckRegion(space, HINT, HINT, HINT + PAGE_SIZE, 0);
    // PROT_SEM (8) is ignored, as calc_vm_prot_bits ignores it.
    CHECK_EQUAL(mapAt(space, 2 * HINT, PAGE_SIZE, PROT_READ | PROT_EXEC | 0x8, PRIVATE), (int64_t)(2 * HINT));
    fakeSpaceCheckRegion(space, 2 * HINT, 2 * HINT, 2 * HINT + PAGE_SIZE, REGION_READ | REGION_EXEC);
    CHECK_EQUAL(mapAt(space, 3 * HINT, PAGE_SIZE, PROT_WRITE, PRIVATE), (int64_t)(3 * HINT));
    fakeSpaceCheckRegion(space, 3 * HINT, 3 * HINT, 3 * HINT + PAGE_SIZE, REGION_WRITE | REGION_ACCOUNT);
    CHECK_EQUAL(mapAt(space, 4 * HINT, PAGE_SIZE, READ_WRITE, PRIVATE | MAP_GROWSDOWN), (int64_t)(4 * HINT));
    fakeSpaceCheckRegion(space, 4 * HINT, 4 * HINT, 4 * HINT + PAGE_SIZE, RW | REGION_GROWS_DOWN);
    addressSpacePut(space);
}

TEST(mmapRefusesAPrivateWritableMappingLargerThanRam) {
    struct AddressSpace *space = mmapSpace();
    fakeSpaces.ramPages = 16;
    CHECK_EQUAL(mapAt(space, 0, 17 * PAGE_SIZE, READ_WRITE, PRIVATE), -ENOMEM);
    CHECK(mapAt(space, 0, 16 * PAGE_SIZE, READ_WRITE, PRIVATE) > 0);
    // accountable_mapping: not without write, nor with MAP_NORESERVE or droppable.
    CHECK(mapAt(space, 0, 17 * PAGE_SIZE, PROT_READ, PRIVATE) > 0);
    CHECK(mapAt(space, 0, 17 * PAGE_SIZE, READ_WRITE, PRIVATE | MAP_NORESERVE) > 0);
    CHECK(mapAt(space, 0, 17 * PAGE_SIZE, READ_WRITE, MAP_ANONYMOUS | MAP_DROPPABLE) > 0);
    // Shared anonymous memory is shmem's, charged whatever its rights.
    CHECK_EQUAL(mapAt(space, 0, 17 * PAGE_SIZE, PROT_READ, MAP_ANONYMOUS | MAP_SHARED), -ENOMEM);
    addressSpacePut(space);
}

TEST(mmapAsksToPopulateForPopulateAndLocked) {
    struct AddressSpace *space = mmapSpace();
    uint64_t populate = 0;
    CHECK(mapFull(space, 0, 3, READ_WRITE, PRIVATE | MAP_POPULATE, 0, &populate) > 0);
    CHECK_EQUAL(populate, PAGE_SIZE);
    CHECK(mapFull(space, 0, PAGE_SIZE, READ_WRITE, PRIVATE | MAP_POPULATE | MAP_NONBLOCK, 0, &populate) > 0);
    CHECK_EQUAL(populate, 0);
    CHECK(mapFull(space, 0, 2 * PAGE_SIZE, READ_WRITE, PRIVATE | MAP_LOCKED, 0, &populate) > 0);
    CHECK_EQUAL(populate, 2 * PAGE_SIZE);
    populate = 1;
    CHECK_EQUAL(mapFull(space, 0, 0, READ_WRITE, PRIVATE | MAP_POPULATE, 0, &populate), -EINVAL);
    CHECK_EQUAL(populate, 0);
    addressSpacePut(space);
}

// calc_vm_flag_bits: MAP_LOCKED's VM_LOCKED, its pages counted in locked_vm; it joins only a locked neighbour.
TEST(mmapLockedMarksItsRegion) {
    struct AddressSpace *space = mmapSpace();
    uint64_t populate = 0;
    REQUIRE_EQUAL(mapFull(space, HINT, 2 * PAGE_SIZE, READ_WRITE, PRIVATE | MAP_LOCKED, 0, &populate), (int64_t)HINT);
    fakeSpaceCheckRegion(space, HINT, HINT, HINT + 2 * PAGE_SIZE, RW | REGION_LOCKED);
    CHECK_EQUAL(space->pageCounts.locked, 2u);
    REQUIRE_EQUAL(mapAt(space, HINT + 2 * PAGE_SIZE, PAGE_SIZE, READ_WRITE, PRIVATE), (int64_t)(HINT + 2 * PAGE_SIZE));
    CHECK_EQUAL(space->regionCount, 2u);
    CHECK_EQUAL(space->pageCounts.locked, 2u);
    fakeSpaceCheckRegions(space);
    addressSpacePut(space);
}

// do_mmap adds mm->def_flags (mlockall's MCL_FUTURE): a new region locked, counted and given to the populate whole, as
// a MAP_LOCKED one; with MCL_ONFAULT locked on fault, still given to the populate, which skips it. Droppable memory
// too: v6.12's mmap_region clears the lock only for special mappings.
TEST(mmapTakesTheSpacesDefaultLockFlags) {
    static constexpr enum RegionFlags ON_FAULT = REGION_LOCKED | REGION_LOCK_ON_FAULT;
    struct AddressSpace *space = mmapSpace();
    space->defaultFlags = REGION_LOCKED;
    uint64_t populate = 0;
    REQUIRE_EQUAL(mapFull(space, HINT, 2 * PAGE_SIZE, READ_WRITE, PRIVATE, 0, &populate), (int64_t)HINT);
    fakeSpaceCheckRegion(space, HINT, HINT, HINT + 2 * PAGE_SIZE, RW | REGION_LOCKED);
    CHECK_EQUAL(populate, 2 * PAGE_SIZE);
    CHECK_EQUAL(space->pageCounts.locked, 2u);
    space->defaultFlags = ON_FAULT;
    REQUIRE_EQUAL(mapFull(space, 2 * HINT, PAGE_SIZE, READ_WRITE, PRIVATE, 0, &populate), (int64_t)(2 * HINT));
    fakeSpaceCheckRegion(space, 2 * HINT, 2 * HINT, 2 * HINT + PAGE_SIZE, RW | ON_FAULT);
    CHECK_EQUAL(populate, PAGE_SIZE);
    REQUIRE_EQUAL(mapFull(space, 3 * HINT, PAGE_SIZE, READ_WRITE, MAP_ANONYMOUS | MAP_DROPPABLE, 0, &populate),
                  (int64_t)(3 * HINT));
    fakeSpaceCheckRegion(space, 3 * HINT, 3 * HINT, 3 * HINT + PAGE_SIZE,
                         REGION_READ | REGION_WRITE | REGION_DROPPABLE | REGION_NO_RESERVE | REGION_WIPE_ON_FORK |
                             REGION_DONT_DUMP | ON_FAULT);
    CHECK_EQUAL(space->pageCounts.locked, 4u);
    fakeSpaceCheckRegions(space);
    addressSpacePut(space);
}

TEST(mmapPopulateWritesWritableRegionsAndReadsTheRest) {
    struct AddressSpace *space = mmapSpace();
    REQUIRE_EQUAL(mapAt(space, HINT, 3 * PAGE_SIZE, READ_WRITE, PRIVATE), (int64_t)HINT);
    REQUIRE_EQUAL(mapAt(space, HINT + 4 * PAGE_SIZE, PAGE_SIZE, PROT_READ, PRIVATE), (int64_t)(HINT + 4 * PAGE_SIZE));
    REQUIRE_EQUAL(mapAt(space, HINT + 5 * PAGE_SIZE, PAGE_SIZE, 0, PRIVATE), (int64_t)(HINT + 5 * PAGE_SIZE));
    mmapPopulate(space, HINT, 6 * PAGE_SIZE);
    for (uint64_t page = 0; page < 3; page++) {
        struct PageTranslation translation = fakeSpaceTranslate(space, HINT + page * PAGE_SIZE);
        CHECK((translation.flags & PAGE_WRITE) != 0);
        CHECK(translation.physical != fakeSpaces.memory.zeroPage);
    }
    CHECK(!isMapped(space, HINT + 3 * PAGE_SIZE));
    CHECK_EQUAL(fakeSpaceTranslate(space, HINT + 4 * PAGE_SIZE).physical, fakeSpaces.memory.zeroPage);
    CHECK(!isMapped(space, HINT + 5 * PAGE_SIZE));
    addressSpacePut(space);
}

// addressSpaceMapRegion checks the count itself, as addressSpaceAddRegion does, for callers other than mmap's.
TEST(mapRegionRefusesPastMaxMapCountAndOffAPage) {
    struct AddressSpace *space = mmapSpace();
    fakeSpaces.memory.maxMapCount = 1;
    REQUIRE_EQUAL(addressSpaceAddRegion(space, HINT, PAGE_SIZE, RW), 0);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, 2 * HINT, PAGE_SIZE, RW), 0);
    CHECK_EQUAL(addressSpaceMapRegion(space, 3 * HINT, PAGE_SIZE, RW), -ENOMEM);
    CHECK_EQUAL(space->regionCount, 2);
    fakeSpaces.memory.maxMapCount = FAKE_SPACE_MAX_MAP_COUNT;
    CHECK_EQUAL(addressSpaceMapRegion(space, 3 * HINT + 1, PAGE_SIZE, RW), -EINVAL);
    CHECK_EQUAL(addressSpaceMapRegion(space, 3 * HINT, PAGE_SIZE, RW), 0);
    CHECK_EQUAL(space->regionCount, 3);
    addressSpacePut(space);
}

TEST(munmapChecksItsRangeThenUnmapsWholePages) {
    struct AddressSpace *space = mmapSpace();
    REQUIRE_EQUAL(mapAt(space, HINT, 4 * PAGE_SIZE, READ_WRITE, PRIVATE), (int64_t)HINT);
    CHECK_EQUAL(mmapUnmap(space, HINT + 1, PAGE_SIZE), -EINVAL);
    CHECK_EQUAL(mmapUnmap(space, HINT, 0), -EINVAL);
    CHECK_EQUAL(mmapUnmap(space, MMAP_TASK_SIZE - PAGE_SIZE, 2 * PAGE_SIZE), -EINVAL);
    CHECK_EQUAL(mmapUnmap(space, MMAP_TASK_SIZE + PAGE_SIZE, PAGE_SIZE), -EINVAL);
    CHECK_EQUAL(mmapUnmap(space, MMAP_TASK_SIZE, 0), -EINVAL);
    fakeSpaceCheckRegion(space, HINT, HINT, HINT + 4 * PAGE_SIZE, RW);
    // One byte unmaps its whole page; nothing there is no error.
    CHECK_EQUAL(mmapUnmap(space, HINT, 1), 0);
    fakeSpaceCheckRegion(space, HINT, HINT + PAGE_SIZE, HINT + 4 * PAGE_SIZE, RW);
    CHECK_EQUAL(mmapUnmap(space, 2 * HINT, PAGE_SIZE), 0);
    CHECK_EQUAL(space->regionCount, 1);
    addressSpacePut(space);
}

TEST(randomizePagePicksAPageWithinTheRange) {
    CHECK_EQUAL(mmapRandomizePage(MMAP_32BIT_START, MMAP_32BIT_RANGE, 8192 + 3), MMAP_32BIT_START + 3 * PAGE_SIZE);
    // A start off a page rounds up, the range shrinking by as much: two pages left.
    CHECK_EQUAL(mmapRandomizePage(0x40000800, 0x3000, 3), 0x40002000);
}
