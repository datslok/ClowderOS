// The page fault under its space's lock (syscall/fault.h), as Linux's lock_mm_and_find_vma: the read lock for the
// page, the write lock only to grow a stack, every lock let go after; a fault that may not wait fails rather than
// wait. On one fake core, its threads run for real, so a fault that waits sleeps.
#include "address_space_helpers.h"
#include "arch/paging.h"
#include "fake_core.h"
#include "sched/rwsem.h"
#include "syscall/fault.h"
#include "test.h"

static constexpr uint64_t USER_VIRTUAL = 0x400000;
static constexpr uint64_t STACK_TOP = 0x7ffff0000000;
static constexpr uint64_t STACK_LIMIT = 8 * 1024 * 1024;
static constexpr uint64_t WRITE = PAGE_FAULT_WRITE | PAGE_FAULT_USER;

static struct FakeCore core;

static struct AddressSpace *spaceWith(uint64_t start, uint64_t size, enum RegionFlags flags) {
    fakeCoreStart(&core, 2'100'000, 1'000'000'000);
    fakeSpacesStart(FAKE_PHYSICAL_PAGES);
    struct AddressSpace *space = fakeSpaceCreate();
    space->stackLimit = STACK_LIMIT;
    REQUIRE_EQUAL(addressSpaceAddRegion(space, start, size, flags), 0);
    return space;
}

static bool mapped(const struct AddressSpace *space, uint64_t virtual) {
    struct PageTranslation translation = {};
    return pageTableTranslate(&fakeSpaces.tables, space->root, virtual, &translation) == 0;
}

static uint64_t stackStart(const struct AddressSpace *space) {
    return addressSpaceFindRegion(space, 0)->start;
}

TEST(aFaultMapsItsPageAndLetsGoOfTheLock) {
    struct AddressSpace *space = spaceWith(USER_VIRTUAL, PAGE_SIZE, REGION_READ | REGION_WRITE);
    CHECK_EQUAL(faultUserMemory(space, USER_VIRTUAL, WRITE, true), FAULT_HANDLED);
    CHECK(mapped(space, USER_VIRTUAL));
    CHECK_EQUAL(space->mmapLock.count, 0);
    CHECK_EQUAL(faultUserMemory(space, USER_VIRTUAL + PAGE_SIZE, WRITE, true), FAULT_MAP_ERROR);
    CHECK_EQUAL(space->mmapLock.count, 0);
}

TEST(aFaultBelowAStackGrowsItAndLetsGoOfTheLock) {
    struct AddressSpace *space =
        spaceWith(STACK_TOP - PAGE_SIZE, PAGE_SIZE, REGION_READ | REGION_WRITE | REGION_GROWS_DOWN);
    CHECK_EQUAL(faultUserMemory(space, STACK_TOP - 3 * PAGE_SIZE, WRITE, true), FAULT_HANDLED);
    CHECK_EQUAL(stackStart(space), STACK_TOP - 3 * PAGE_SIZE);
    CHECK(mapped(space, STACK_TOP - 3 * PAGE_SIZE));
    CHECK_EQUAL(space->mmapLock.count, 0);
    // Past the limit: refused, the write lock let go too.
    CHECK_EQUAL(faultUserMemory(space, STACK_TOP - STACK_LIMIT - 1, WRITE, true), FAULT_MAP_ERROR);
    CHECK_EQUAL(stackStart(space), STACK_TOP - 3 * PAGE_SIZE);
    CHECK_EQUAL(space->mmapLock.count, 0);
}

// Kernel code with no exception table entry: the lock taken is refused at once, and a stack is never grown, even with
// the lock free, as Linux's upgrade_mmap_lock_carefully.
TEST(aFaultThatMayNotWaitFailsRatherThanWait) {
    struct AddressSpace *space = spaceWith(USER_VIRTUAL, PAGE_SIZE, REGION_READ | REGION_WRITE);
    rwsemWriteLock(&space->mmapLock);
    CHECK_EQUAL(faultUserMemory(space, USER_VIRTUAL, WRITE, false), FAULT_MAP_ERROR);
    CHECK(!mapped(space, USER_VIRTUAL));
    CHECK_EQUAL(space->mmapLock.count, RWSEM_WRITER_LOCKED);
    rwsemWriteUnlock(&space->mmapLock);
    CHECK_EQUAL(faultUserMemory(space, USER_VIRTUAL, WRITE, false), FAULT_HANDLED);
    REQUIRE_EQUAL(addressSpaceAddRegion(space, STACK_TOP - PAGE_SIZE, PAGE_SIZE, REGION_READ | REGION_GROWS_DOWN), 0);
    CHECK_EQUAL(faultUserMemory(space, STACK_TOP - 2 * PAGE_SIZE, WRITE, false), FAULT_MAP_ERROR);
    CHECK_EQUAL(addressSpaceFindRegion(space, STACK_TOP - 2 * PAGE_SIZE)->start, STACK_TOP - PAGE_SIZE);
    CHECK_EQUAL(space->mmapLock.count, 0);
}

static struct AddressSpace *faultedSpace;
static enum AddressSpaceFault faultResult;
static bool faultDone;

static void faultAndRecord(void *) {
    faultResult = faultUserMemory(faultedSpace, USER_VIRTUAL, WRITE, true);
    faultDone = true;
}

// A fault that may wait sleeps until the writer lets go, then maps its page.
TEST(aFaultThatMayWaitSleepsUntilTheWriterLetsGo) {
    faultedSpace = spaceWith(USER_VIRTUAL, PAGE_SIZE, REGION_READ | REGION_WRITE);
    faultDone = false;
    rwsemWriteLock(&faultedSpace->mmapLock);
    struct Thread *thread = threadMake(&core.queue, faultAndRecord, nullptr, "fault");
    REQUIRE(thread != nullptr);
    runQueueAdd(&core.queue, thread);
    CHECK(!faultDone);
    CHECK(!mapped(faultedSpace, USER_VIRTUAL));
    rwsemWriteUnlock(&faultedSpace->mmapLock);
    CHECK(faultDone);
    CHECK_EQUAL(faultResult, FAULT_HANDLED);
    CHECK(mapped(faultedSpace, USER_VIRTUAL));
    CHECK_EQUAL(faultedSpace->mmapLock.count, 0);
}
