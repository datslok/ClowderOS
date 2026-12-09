// brk(2) (mm/brk.h), by Linux v6.12's sys_brk, check_brk_limits, do_brk_flags and vma_prev_limit (mm/mmap.c), and
// the man page brk(2): the break returned on success, the old one on a refusal, nothing changed then.
#include "address_space_helpers.h"
#include "arch/paging.h"
#include "mm/brk.h"
#include "mm/mmap.h"
#include "test.h"

// The break's start, just above the program's bss.
static constexpr uint64_t START = 0x600000;
static constexpr enum RegionFlags RW = REGION_READ | REGION_WRITE | REGION_ACCOUNT;
static constexpr uint64_t WRITE_FAULT = PAGE_FAULT_WRITE | PAGE_FAULT_USER;

static struct AddressSpace *brkSpace(void) {
    fakeSpacesStart(FAKE_PHYSICAL_PAGES);
    struct AddressSpace *space = fakeSpaceCreate();
    space->startBrk = START;
    space->brk = START;
    REQUIRE_EQUAL(addressSpaceAddRegion(space, START - 2 * PAGE_SIZE, 2 * PAGE_SIZE, RW), 0);
    return space;
}

static void checkRegion(const struct AddressSpace *space, uint64_t address, uint64_t start, uint64_t end) {
    fakeSpaceCheckRegion(space, address, start, end, RW);
}

static bool isMapped(const struct AddressSpace *space, uint64_t virtual) {
    struct PageTranslation translation = {};
    return pageTableTranslate(&fakeSpaces.tables, space->root, virtual, &translation) == 0;
}

// A refusal answers the old break and changes nothing.
static void checkRefused(struct AddressSpace *space, uint64_t address) {
    uint64_t before = space->brk;
    uint64_t regions = space->regionCount;
    CHECK_EQUAL(brkChange(space, address), before);
    CHECK_EQUAL(space->brk, before);
    CHECK_EQUAL(space->regionCount, regions);
}

TEST(brkOfZeroOrBelowTheStartAnswersTheBreak) {
    struct AddressSpace *space = brkSpace();
    checkRefused(space, 0);
    checkRefused(space, START - 1);
    addressSpacePut(space);
}

TEST(brkGrowsARegionOfItsOwnAboveTheBss) {
    struct AddressSpace *space = brkSpace();
    CHECK_EQUAL(brkChange(space, START + 1), START + 1);
    CHECK_EQUAL(space->brk, START + 1);
    // The heap's region joins only one from startBrk up: the bss below keeps its own.
    CHECK_EQUAL(space->regionCount, 2);
    checkRegion(space, START, START, START + PAGE_SIZE);
    checkRegion(space, START - 1, START - 2 * PAGE_SIZE, START);
    CHECK_EQUAL(brkChange(space, START + 3 * PAGE_SIZE), START + 3 * PAGE_SIZE);
    CHECK_EQUAL(space->regionCount, 2);
    checkRegion(space, START, START, START + 3 * PAGE_SIZE);
    // Nothing is mapped until touched.
    CHECK(!isMapped(space, START));
    CHECK_EQUAL(addressSpaceFault(space, START + 2 * PAGE_SIZE, WRITE_FAULT), FAULT_HANDLED);
    addressSpacePut(space);
}

TEST(brkWithinAPageChangesOnlyTheValue) {
    struct AddressSpace *space = brkSpace();
    REQUIRE_EQUAL(brkChange(space, START + 1), START + 1);
    CHECK_EQUAL(brkChange(space, START + PAGE_SIZE - 1), START + PAGE_SIZE - 1);
    CHECK_EQUAL(brkChange(space, START + 5), START + 5);
    CHECK_EQUAL(space->brk, START + 5);
    checkRegion(space, START, START, START + PAGE_SIZE);
    addressSpacePut(space);
}

TEST(brkShrinksAndFreesThePagesAbove) {
    struct AddressSpace *space = brkSpace();
    REQUIRE_EQUAL(brkChange(space, START + 4 * PAGE_SIZE), START + 4 * PAGE_SIZE);
    REQUIRE_EQUAL(addressSpaceFault(space, START, WRITE_FAULT), FAULT_HANDLED);
    REQUIRE_EQUAL(addressSpaceFault(space, START + 3 * PAGE_SIZE, WRITE_FAULT), FAULT_HANDLED);
    CHECK_EQUAL(brkChange(space, START + PAGE_SIZE - 1), START + PAGE_SIZE - 1);
    checkRegion(space, START, START, START + PAGE_SIZE);
    CHECK(isMapped(space, START));
    CHECK(!isMapped(space, START + 3 * PAGE_SIZE));
    CHECK_EQUAL(brkChange(space, START), START);
    CHECK_EQUAL(space->regionCount, 1);
    CHECK(!isMapped(space, START));
    addressSpacePut(space);
}

TEST(brkShrinkIsRefusedWhereNoRegionLies) {
    struct AddressSpace *space = brkSpace();
    REQUIRE_EQUAL(brkChange(space, START + 3 * PAGE_SIZE), START + 3 * PAGE_SIZE);
    REQUIRE_EQUAL(addressSpaceUnmap(space, START, 3 * PAGE_SIZE), 0);
    // A region above the old break is not one in the range.
    REQUIRE_EQUAL(addressSpaceAddRegion(space, START + 8 * PAGE_SIZE, PAGE_SIZE, RW), 0);
    checkRefused(space, START);
    addressSpacePut(space);
}

TEST(brkKeepsAPageBelowTheNextRegion) {
    struct AddressSpace *space = brkSpace();
    REQUIRE_EQUAL(addressSpaceAddRegion(space, START + 4 * PAGE_SIZE, PAGE_SIZE, RW), 0);
    CHECK_EQUAL(brkChange(space, START + 3 * PAGE_SIZE), START + 3 * PAGE_SIZE);
    checkRefused(space, START + 3 * PAGE_SIZE + 1);
    addressSpacePut(space);
}

TEST(brkKeepsOutOfAStacksGuardGap) {
    struct AddressSpace *space = brkSpace();
    uint64_t stack = START + FAKE_SPACE_GUARD_GAP + 4 * PAGE_SIZE;
    REQUIRE_EQUAL(addressSpaceAddRegion(space, stack, PAGE_SIZE, RW | REGION_GROWS_DOWN), 0);
    CHECK_EQUAL(brkChange(space, START + 3 * PAGE_SIZE), START + 3 * PAGE_SIZE);
    checkRefused(space, START + 3 * PAGE_SIZE + 1);
    addressSpacePut(space);
}

TEST(brkIsRefusedPastUserSpaceOrBelowTheMinimum) {
    struct AddressSpace *space = brkSpace();
    space->startBrk = MMAP_TASK_SIZE - PAGE_SIZE;
    space->brk = space->startBrk;
    CHECK_EQUAL(brkChange(space, MMAP_TASK_SIZE), MMAP_TASK_SIZE);
    checkRefused(space, MMAP_TASK_SIZE + 1);
    // PAGE_ALIGN wraps to 0: a growth of nearly 2^64.
    checkRefused(space, UINT64_MAX);
    // check_brk_limits' security_mmap_addr: the growth starts below mmap_min_addr.
    space->startBrk = PAGE_SIZE;
    space->brk = PAGE_SIZE;
    checkRefused(space, 2 * PAGE_SIZE);
    addressSpacePut(space);
}

TEST(brkIsRefusedToGrowByMoreThanRam) {
    struct AddressSpace *space = brkSpace();
    fakeSpaces.ramPages = 16;
    checkRefused(space, START + 17 * PAGE_SIZE);
    // Only the pages added count, as do_brk_flags charges them.
    CHECK_EQUAL(brkChange(space, START + 16 * PAGE_SIZE), START + 16 * PAGE_SIZE);
    CHECK_EQUAL(brkChange(space, START + 32 * PAGE_SIZE), START + 32 * PAGE_SIZE);
    addressSpacePut(space);
}

TEST(brkIsRefusedPastMaxMapCountOrWithoutARecord) {
    struct AddressSpace *space = brkSpace();
    fakeSpaces.memory.maxMapCount = 0;
    checkRefused(space, START + PAGE_SIZE);
    fakeSpaces.memory.maxMapCount = FAKE_SPACE_MAX_MAP_COUNT;
    fakeSpaces.regionsMost = fakeSpaces.regionsMade;
    checkRefused(space, START + PAGE_SIZE);
    addressSpacePut(space);
}

// mlockall's MCL_FUTURE (mm->def_flags): the heap's new pages locked and counted, and given to the populate only when
// the break grew past its page, as sys_brk's mm_populate(oldbrk, newbrk - oldbrk).
TEST(brkTakesTheSpacesDefaultLockFlags) {
    struct AddressSpace *space = brkSpace();
    space->defaultFlags = REGION_LOCKED;
    REQUIRE_EQUAL(brkChange(space, START + 1), START + 1);
    fakeSpaceCheckRegion(space, START, START, START + PAGE_SIZE, RW | REGION_LOCKED);
    struct PopulateRange range = brkPopulateRange(space, START);
    CHECK_EQUAL(range.start, START);
    CHECK_EQUAL(range.length, PAGE_SIZE);
    REQUIRE_EQUAL(brkChange(space, START + 2), START + 2);
    CHECK_EQUAL(brkPopulateRange(space, START + 1).length, 0u);
    REQUIRE_EQUAL(brkChange(space, START + 3 * PAGE_SIZE), START + 3 * PAGE_SIZE);
    range = brkPopulateRange(space, START + 2);
    CHECK_EQUAL(range.start, START + PAGE_SIZE);
    CHECK_EQUAL(range.length, 2 * PAGE_SIZE);
    CHECK_EQUAL(space->pageCounts.locked, 3u);
    // Shrinking, or refused: nothing.
    REQUIRE_EQUAL(brkChange(space, START + PAGE_SIZE), START + PAGE_SIZE);
    CHECK_EQUAL(brkPopulateRange(space, START + 3 * PAGE_SIZE).length, 0u);
    CHECK_EQUAL(space->pageCounts.locked, 1u);
    fakeSpaces.memory.maxMapCount = 0;
    checkRefused(space, START + 2 * PAGE_SIZE);
    CHECK_EQUAL(brkPopulateRange(space, START + PAGE_SIZE).length, 0u);
    fakeSpaces.memory.maxMapCount = FAKE_SPACE_MAX_MAP_COUNT;
    // Without the default, growth is neither locked nor populated.
    space->defaultFlags = 0;
    REQUIRE_EQUAL(brkChange(space, START + 2 * PAGE_SIZE), START + 2 * PAGE_SIZE);
    CHECK_EQUAL(brkPopulateRange(space, START + PAGE_SIZE).length, 0u);
    CHECK_EQUAL(space->pageCounts.locked, 1u);
    addressSpacePut(space);
}
