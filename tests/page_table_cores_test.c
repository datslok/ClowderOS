// The kernel's page tables with many cores mapping at once (mm/page_table.h), on real Windows threads standing in for
// them: their ranges never overlap, but they share the tables above, which one of them makes.
#include "arch/paging.h"
#include "arch/spinlock.h"
#include "mm/page_table.h"
#include "page_table_helpers.h"
#include "test.h"
#include "thread_helpers.h"

static constexpr unsigned CORES = 8;
static constexpr uint64_t VIRTUAL = 0xffff800040000000;
static constexpr uint64_t PHYSICAL = 0x80000000;
static constexpr uint64_t KERNEL_FLAGS = PAGE_WRITE | PAGE_GLOBAL | PAGE_NO_EXECUTE;
// Every core's pages in one 2 MiB stretch, interleaved: all share the same three tables below the root.
static constexpr unsigned PAGES_A_CORE = 512 / CORES;
static constexpr unsigned ROUNDS = 50;

static struct SpinNodes nodes[CORES];
static thread_local unsigned threadCore;

static unsigned currentCore(void) {
    return threadCore;
}

// The fake table pages behind a lock: the helper is not made for threads, the code tested is.
static struct FakePhysical fake;
static struct PageTableMemory inner;
static struct SpinLock fakeLock;
static uint64_t root;

static int lockedAllocate(void *, uint64_t *physical) {
    spinLock(&fakeLock);
    int error = inner.allocate(inner.context, physical);
    spinUnlock(&fakeLock);
    return error;
}

static void *lockedReach(void *, uint64_t physical) {
    spinLock(&fakeLock);
    void *address = inner.reach(inner.context, physical);
    spinUnlock(&fakeLock);
    return address;
}

static void lockedFree(void *, uint64_t physical) {
    spinLock(&fakeLock);
    inner.free(inner.context, physical);
    spinUnlock(&fakeLock);
}

static const struct PageTableMemory memory = {.allocate = lockedAllocate, .reach = lockedReach, .free = lockedFree};

// Pages handed out and not given back: a freed page may be handed out again, so freedCount alone does not say.
static size_t tablesHeld(void) {
    size_t held = fake.used;
    for (size_t index = 0; index < fake.used; index++) {
        held -= fake.freed[index];
    }
    return held;
}

static unsigned started;
static int failures;

static uint64_t pageOf(unsigned core, unsigned index) {
    return (uint64_t)(index * CORES + core) * PAGE_SIZE;
}

static void mapPages(void *argument) {
    threadCore = (unsigned)(uintptr_t)argument;
    // All cores start at once, so the first tables are wanted by all.
    __atomic_add_fetch(&started, 1, __ATOMIC_ACQ_REL);
    while (__atomic_load_n(&started, __ATOMIC_ACQUIRE) < CORES) {
    }
    for (unsigned index = 0; index < PAGES_A_CORE; index++) {
        uint64_t offset = pageOf(threadCore, index);
        if (pageTableMap(&memory, root, VIRTUAL + offset, PHYSICAL + offset, PAGE_SIZE, KERNEL_FLAGS, PAGE_SIZE) != 0) {
            __atomic_add_fetch(&failures, 1, __ATOMIC_RELAXED);
        }
    }
}

// Each table made once: a core finding another made it first gives its own back. Every page maps where it should.
TEST(coresMappingAtOnceShareTheTablesAboveThem) {
    spinLockUseCores(&(struct SpinCores){.nodes = nodes, .count = CORES, .thisCore = currentCore});
    for (unsigned round = 0; round < ROUNDS; round++) {
        fakePhysicalInit(&fake, FAKE_PHYSICAL_PAGES);
        inner = fakePhysicalMemory(&fake);
        REQUIRE_EQUAL(pageTableCreate(&memory, &root), 0);
        started = 0;
        failures = 0;
        struct TestThread *threads[CORES];
        for (unsigned core = 0; core < CORES; core++) {
            REQUIRE((threads[core] = testThreadStart(mapPages, (void *)(uintptr_t)core)) != nullptr);
        }
        for (unsigned core = 0; core < CORES; core++) {
            REQUIRE(testThreadJoin(threads[core]));
        }
        REQUIRE_EQUAL(failures, 0);
        // The root and the three tables below it: the rest given back.
        REQUIRE_EQUAL(tablesHeld(), 4u);
        for (unsigned page = 0; page < 512; page++) {
            struct PageTranslation translation = {};
            REQUIRE_EQUAL(pageTableTranslate(&memory, root, VIRTUAL + page * PAGE_SIZE, &translation), 0);
            REQUIRE_EQUAL(translation.physical, PHYSICAL + page * PAGE_SIZE);
        }
    }
}
