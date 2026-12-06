// Faults in user memory (mm/address_space.h's addressSpaceFault), as Linux's do_user_addr_fault: the region looked up,
// access_error, the zero page on reads, a page on writes, the stack grown under Linux's limits.
#include "address_space_helpers.h"
#include "arch/paging.h"
#include "mm/address_space.h"
#include "test.h"

static constexpr uint64_t USER_VIRTUAL = 0x400000;
static constexpr enum RegionFlags READ_WRITE = REGION_READ | REGION_WRITE;
static constexpr enum RegionFlags STACK = REGION_READ | REGION_WRITE | REGION_GROWS_DOWN;
static constexpr uint64_t READ = 0;
static constexpr uint64_t WRITE = PAGE_FAULT_WRITE | PAGE_FAULT_USER;
static constexpr uint64_t WRITE_PRESENT = PAGE_FAULT_WRITE | PAGE_FAULT_PROTECTION | PAGE_FAULT_USER;
static constexpr uint64_t FETCH = PAGE_FAULT_FETCH | PAGE_FAULT_USER;
static constexpr uint64_t STACK_LIMIT = 8 * 1024 * 1024;
// A stack's top, as high as a test with an 8 MiB stack and a region below it needs.
static constexpr uint64_t STACK_TOP = 0x7ffff0000000;

static struct AddressSpace *spaceWith(uint64_t start, uint64_t size, enum RegionFlags flags) {
    fakeSpacesStart(FAKE_PHYSICAL_PAGES);
    struct AddressSpace *space = fakeSpaceCreate();
    space->stackLimit = STACK_LIMIT;
    REQUIRE_EQUAL(addressSpaceAddRegion(space, start, size, flags), 0);
    return space;
}

static uint64_t entryFlags(const struct AddressSpace *space, uint64_t virtual) {
    return fakeSpaceTranslate(space, virtual).flags & ~(PAGE_ACCESSED | PAGE_DIRTY);
}

static bool mapped(const struct AddressSpace *space, uint64_t virtual) {
    struct PageTranslation translation = {};
    return pageTableTranslate(&fakeSpaces.tables, space->root, virtual, &translation) == 0;
}

// A read before any write sees zeros without taking a page: the shared one, read-only, not executable here.
TEST(aReadMapsTheZeroPageReadOnly) {
    struct AddressSpace *space = spaceWith(USER_VIRTUAL, 4 * PAGE_SIZE, READ_WRITE);
    size_t used = fakeSpaces.physical.used;
    CHECK_EQUAL(addressSpaceFault(space, USER_VIRTUAL + PAGE_SIZE + 12, READ), FAULT_HANDLED);
    CHECK_EQUAL(fakeSpaceTranslate(space, USER_VIRTUAL + PAGE_SIZE).physical, fakeSpaces.memory.zeroPage);
    CHECK_EQUAL(entryFlags(space, USER_VIRTUAL + PAGE_SIZE), PAGE_PRESENT | PAGE_USER | PAGE_NO_EXECUTE);
    // Three tables below the root, no page.
    CHECK_EQUAL(fakeSpaces.physical.used, used + 3);
    CHECK(!mapped(space, USER_VIRTUAL));
    CHECK(!mapped(space, USER_VIRTUAL + 2 * PAGE_SIZE));
}

TEST(aWriteMapsANewPage) {
    struct AddressSpace *space = spaceWith(USER_VIRTUAL, 4 * PAGE_SIZE, READ_WRITE);
    CHECK_EQUAL(addressSpaceFault(space, USER_VIRTUAL + 8, WRITE), FAULT_HANDLED);
    CHECK(fakeSpaceTranslate(space, USER_VIRTUAL).physical != fakeSpaces.memory.zeroPage);
    CHECK_EQUAL(entryFlags(space, USER_VIRTUAL), PAGE_PRESENT | PAGE_USER | PAGE_WRITE | PAGE_NO_EXECUTE);
    CHECK_EQUAL(*fakeSpaceByte(space, USER_VIRTUAL + 8), 0);
    CHECK_EQUAL(fakeSpaces.flushCount, 0u);
}

// Linux's wp_page_copy from the zero page: a zeroed page, no copy; the old entry flushed here and the generation
// raised, so a core keeping the space loaded flushes it too; the zero page itself untouched.
TEST(aWriteAfterAReadReplacesTheZeroPage) {
    struct AddressSpace *space = spaceWith(USER_VIRTUAL, 4 * PAGE_SIZE, READ_WRITE);
    REQUIRE_EQUAL(addressSpaceFault(space, USER_VIRTUAL, READ), FAULT_HANDLED);
    CHECK_EQUAL(addressSpaceFault(space, USER_VIRTUAL + 100, WRITE_PRESENT), FAULT_HANDLED);
    CHECK(fakeSpaceTranslate(space, USER_VIRTUAL).physical != fakeSpaces.memory.zeroPage);
    CHECK_EQUAL(entryFlags(space, USER_VIRTUAL), PAGE_PRESENT | PAGE_USER | PAGE_WRITE | PAGE_NO_EXECUTE);
    CHECK_EQUAL(fakeSpaces.flushCount, 1u);
    CHECK_EQUAL(fakeSpaces.flushed[0], USER_VIRTUAL);
    CHECK_EQUAL(space->tlbGeneration, 1u);
    *fakeSpaceByte(space, USER_VIRTUAL + 100) = 0x5a;
    const unsigned char *zero = fakeSpaces.tables.reach(fakeSpaces.tables.context, fakeSpaces.memory.zeroPage);
    CHECK_EQUAL(zero[100], 0);
}

// Another core's stale entry faulted where the page is already as the access needs: run it again, nothing changed.
TEST(aFaultWhereThePageIsMappedIsHandled) {
    struct AddressSpace *space = spaceWith(USER_VIRTUAL, PAGE_SIZE, READ_WRITE);
    REQUIRE_EQUAL(addressSpaceFault(space, USER_VIRTUAL, WRITE), FAULT_HANDLED);
    uint64_t physical = fakeSpaceTranslate(space, USER_VIRTUAL).physical;
    size_t used = fakeSpaces.physical.used;
    CHECK_EQUAL(addressSpaceFault(space, USER_VIRTUAL, WRITE_PRESENT), FAULT_HANDLED);
    CHECK_EQUAL(addressSpaceFault(space, USER_VIRTUAL, READ), FAULT_HANDLED);
    CHECK_EQUAL(fakeSpaceTranslate(space, USER_VIRTUAL).physical, physical);
    CHECK_EQUAL(fakeSpaces.physical.used, used);
    CHECK_EQUAL(fakeSpaces.flushCount, 0u);
    CHECK_EQUAL(space->tlbGeneration, 0u);
}

// No region at the address, nor a stack above it: SEGV_MAPERR, nothing mapped.
TEST(noRegionIsAMapError) {
    struct AddressSpace *space = spaceWith(USER_VIRTUAL, PAGE_SIZE, READ_WRITE);
    CHECK_EQUAL(addressSpaceFault(space, USER_VIRTUAL - 1, READ), FAULT_MAP_ERROR);
    CHECK_EQUAL(addressSpaceFault(space, USER_VIRTUAL + PAGE_SIZE, WRITE), FAULT_MAP_ERROR);
    CHECK_EQUAL(addressSpaceFault(space, 0, READ), FAULT_MAP_ERROR);
    CHECK_EQUAL(addressSpaceFault(space, USER_SPACE_END, READ), FAULT_MAP_ERROR);
    CHECK_EQUAL(addressSpaceFault(space, 0xffff800000000000, READ), FAULT_MAP_ERROR);
    CHECK(!mapped(space, USER_VIRTUAL - PAGE_SIZE));
    CHECK(!mapped(space, USER_VIRTUAL));
}

// access_error: a write where the region forbids it, anything in a PROT_NONE region, a protection key's refusal.
TEST(anAccessTheRegionForbidsIsAnAccessError) {
    struct AddressSpace *space = spaceWith(USER_VIRTUAL, PAGE_SIZE, REGION_READ);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, USER_VIRTUAL + PAGE_SIZE, PAGE_SIZE, 0), 0);
    CHECK_EQUAL(addressSpaceFault(space, USER_VIRTUAL, WRITE), FAULT_ACCESS_ERROR);
    CHECK_EQUAL(addressSpaceFault(space, USER_VIRTUAL, READ | PAGE_FAULT_KEY), FAULT_ACCESS_ERROR);
    CHECK_EQUAL(addressSpaceFault(space, USER_VIRTUAL + PAGE_SIZE, READ), FAULT_ACCESS_ERROR);
    CHECK_EQUAL(addressSpaceFault(space, USER_VIRTUAL + PAGE_SIZE, FETCH), FAULT_ACCESS_ERROR);
    CHECK(!mapped(space, USER_VIRTUAL));
    CHECK(!mapped(space, USER_VIRTUAL + PAGE_SIZE));
    // A read maps the zero page; a write there after is still refused.
    CHECK_EQUAL(addressSpaceFault(space, USER_VIRTUAL, READ), FAULT_HANDLED);
    CHECK_EQUAL(addressSpaceFault(space, USER_VIRTUAL, WRITE_PRESENT), FAULT_ACCESS_ERROR);
}

// As Linux: access_error does not look at VM_EXEC; the page goes in without execute rights and the fetch faults
// again on it, present, which is refused.
TEST(runningARegionWithoutExecuteIsRefusedOnItsPage) {
    struct AddressSpace *space = spaceWith(USER_VIRTUAL, PAGE_SIZE, READ_WRITE);
    CHECK_EQUAL(addressSpaceFault(space, USER_VIRTUAL, FETCH), FAULT_HANDLED);
    CHECK_EQUAL(entryFlags(space, USER_VIRTUAL), PAGE_PRESENT | PAGE_USER | PAGE_NO_EXECUTE);
    CHECK_EQUAL(addressSpaceFault(space, USER_VIRTUAL, FETCH | PAGE_FAULT_PROTECTION), FAULT_ACCESS_ERROR);
}

TEST(anExecutableRegionsPagesRun) {
    struct AddressSpace *space = spaceWith(USER_VIRTUAL, 2 * PAGE_SIZE, REGION_READ | REGION_EXEC);
    CHECK_EQUAL(addressSpaceFault(space, USER_VIRTUAL, FETCH), FAULT_HANDLED);
    CHECK_EQUAL(entryFlags(space, USER_VIRTUAL), PAGE_PRESENT | PAGE_USER);
}

// What the fault's caller does with FAULT_GROW_STACK (syscall/fault.h), without the lock: grown, then faulted again.
static enum AddressSpaceFault faultGrowing(struct AddressSpace *space, uint64_t address, uint64_t errorCode) {
    enum AddressSpaceFault result = addressSpaceFault(space, address, errorCode);
    if (result != FAULT_GROW_STACK) {
        return result;
    }
    return addressSpaceGrowStack(space, address) ? addressSpaceFault(space, address, errorCode) : FAULT_MAP_ERROR;
}

// Growing needs the lock for writing, so the read-locked fault only says so, changing nothing.
TEST(aFaultBelowAStackAsksForItToGrow) {
    struct AddressSpace *space = spaceWith(STACK_TOP - PAGE_SIZE, PAGE_SIZE, STACK);
    CHECK_EQUAL(addressSpaceFault(space, STACK_TOP - 2 * PAGE_SIZE, WRITE), FAULT_GROW_STACK);
    CHECK_EQUAL(addressSpaceFindRegion(space, 0)->start, STACK_TOP - PAGE_SIZE);
    CHECK(!mapped(space, STACK_TOP - 2 * PAGE_SIZE));
}

// The regions are looked up again under the write lock: one grown meanwhile already holds the address, none is a
// map error.
TEST(growingAStackLooksTheRegionsUpAgain) {
    struct AddressSpace *space = spaceWith(STACK_TOP - 2 * PAGE_SIZE, 2 * PAGE_SIZE, STACK);
    CHECK(addressSpaceGrowStack(space, STACK_TOP - PAGE_SIZE));
    CHECK_EQUAL(addressSpaceFindRegion(space, 0)->start, STACK_TOP - 2 * PAGE_SIZE);
    CHECK(!addressSpaceGrowStack(space, STACK_TOP));
    CHECK(!addressSpaceGrowStack(space, STACK_TOP - STACK_LIMIT - 1));
    CHECK_EQUAL(addressSpaceFindRegion(space, 0)->start, STACK_TOP - 2 * PAGE_SIZE);
}

// expand_downwards: a fault anywhere below a stack grows it to the fault's page, however far below the stack
// pointer; the region keeps its end.
TEST(aStackGrowsDownToTheFault) {
    struct AddressSpace *space = spaceWith(STACK_TOP - 2 * PAGE_SIZE, 2 * PAGE_SIZE, STACK);
    uint64_t address = STACK_TOP - 4 * 1024 * 1024 + 24;
    CHECK_EQUAL(faultGrowing(space, address, WRITE), FAULT_HANDLED);
    const struct Region *region = addressSpaceFindRegion(space, address);
    REQUIRE(region != nullptr);
    CHECK_EQUAL(region->start, address - 24);
    CHECK_EQUAL(region->end, STACK_TOP);
    CHECK_EQUAL(entryFlags(space, address), PAGE_PRESENT | PAGE_USER | PAGE_WRITE | PAGE_NO_EXECUTE);
    CHECK(!mapped(space, STACK_TOP - PAGE_SIZE));
}

// acct_stack_growth: the region's size up to the limit, not a page past it.
TEST(aStackGrowsUpToItsLimit) {
    struct AddressSpace *space = spaceWith(STACK_TOP - PAGE_SIZE, PAGE_SIZE, STACK);
    CHECK_EQUAL(faultGrowing(space, STACK_TOP - STACK_LIMIT - 1, WRITE), FAULT_MAP_ERROR);
    CHECK_EQUAL(addressSpaceFindRegion(space, 0)->start, STACK_TOP - PAGE_SIZE);
    CHECK_EQUAL(faultGrowing(space, STACK_TOP - STACK_LIMIT, READ), FAULT_HANDLED);
    CHECK_EQUAL(addressSpaceFindRegion(space, 0)->start, STACK_TOP - STACK_LIMIT);
}

// stack_guard_gap: a stack stays a gap above an accessible region below that does not grow down.
TEST(aStackStaysTheGuardGapAboveTheRegionBelow) {
    uint64_t below = STACK_TOP - STACK_LIMIT;
    struct AddressSpace *space = spaceWith(below - PAGE_SIZE, PAGE_SIZE, REGION_READ);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, STACK_TOP - PAGE_SIZE, PAGE_SIZE, STACK), 0);
    CHECK_EQUAL(faultGrowing(space, below + FAKE_SPACE_GUARD_GAP - 1, WRITE), FAULT_MAP_ERROR);
    CHECK_EQUAL(faultGrowing(space, below + FAKE_SPACE_GUARD_GAP, WRITE), FAULT_HANDLED);
}

// Linux's vma_is_accessible: a PROT_NONE region below is itself a guard, so the stack may grow up to it; and a stack
// below, growing down too, keeps no gap.
TEST(noGapIsKeptAboveAProtNoneRegionOrAnotherStack) {
    uint64_t below = STACK_TOP - STACK_LIMIT;
    struct AddressSpace *space = spaceWith(below - PAGE_SIZE, PAGE_SIZE, 0);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, STACK_TOP - PAGE_SIZE, PAGE_SIZE, STACK), 0);
    CHECK_EQUAL(faultGrowing(space, below, WRITE), FAULT_HANDLED);
    space = spaceWith(below - PAGE_SIZE, PAGE_SIZE, STACK);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, STACK_TOP - PAGE_SIZE, PAGE_SIZE, STACK), 0);
    CHECK_EQUAL(faultGrowing(space, below, WRITE), FAULT_HANDLED);
}

// mmap_min_addr: never down to the lowest pages, where a null pointer's fields lie.
TEST(aStackNeverGrowsBelowMmapMinAddr) {
    struct AddressSpace *space = spaceWith(FAKE_SPACE_MMAP_MIN + 4 * PAGE_SIZE, PAGE_SIZE, STACK);
    CHECK_EQUAL(faultGrowing(space, FAKE_SPACE_MMAP_MIN - 1, WRITE), FAULT_MAP_ERROR);
    CHECK_EQUAL(faultGrowing(space, FAKE_SPACE_MMAP_MIN, WRITE), FAULT_HANDLED);
}

// A region below a stack, not growing down, is not grown for a fault beneath it.
TEST(onlyAStackGrows) {
    struct AddressSpace *space = spaceWith(USER_VIRTUAL, PAGE_SIZE, READ_WRITE);
    // Refused at once, without the write lock a growth would take.
    CHECK_EQUAL(addressSpaceFault(space, USER_VIRTUAL - 8, WRITE), FAULT_MAP_ERROR);
    CHECK(!addressSpaceGrowStack(space, USER_VIRTUAL - 8));
    CHECK_EQUAL(addressSpaceFindRegion(space, 0)->start, USER_VIRTUAL);
}

// The zero page is every space's: freeing one gives back its own pages only.
TEST(theLastPutKeepsTheZeroPage) {
    struct AddressSpace *space = spaceWith(USER_VIRTUAL, 4 * PAGE_SIZE, READ_WRITE);
    REQUIRE_EQUAL(addressSpaceFault(space, USER_VIRTUAL, READ), FAULT_HANDLED);
    REQUIRE_EQUAL(addressSpaceFault(space, USER_VIRTUAL + PAGE_SIZE, READ), FAULT_HANDLED);
    REQUIRE_EQUAL(addressSpaceFault(space, USER_VIRTUAL + 2 * PAGE_SIZE, WRITE), FAULT_HANDLED);
    addressSpacePut(space);
    CHECK(!fakeSpaces.physical.freed[(fakeSpaces.memory.zeroPage - fakeSpaces.physical.base) / PAGE_SIZE]);
    // The root, three tables and the written page.
    CHECK_EQUAL(fakeSpaces.physical.freedCount, 5u);
}

// No page or table: Linux's VM_FAULT_OOM, nothing mapped; a write over the zero page leaves it mapped.
TEST(runningOutOfPagesIsOutOfMemory) {
    struct AddressSpace *space = spaceWith(USER_VIRTUAL, 4 * PAGE_SIZE, READ_WRITE);
    REQUIRE_EQUAL(addressSpaceFault(space, USER_VIRTUAL, READ), FAULT_HANDLED);
    fakeSpaces.physical.most = fakeSpaces.physical.used;
    CHECK_EQUAL(addressSpaceFault(space, USER_VIRTUAL + PAGE_SIZE, WRITE), FAULT_OUT_OF_MEMORY);
    CHECK(!mapped(space, USER_VIRTUAL + PAGE_SIZE));
    CHECK_EQUAL(addressSpaceFault(space, USER_VIRTUAL, WRITE_PRESENT), FAULT_OUT_OF_MEMORY);
    CHECK_EQUAL(fakeSpaceTranslate(space, USER_VIRTUAL).physical, fakeSpaces.memory.zeroPage);
    CHECK_EQUAL(space->tlbGeneration, 0u);
}
