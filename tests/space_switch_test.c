// The switch between address spaces (sched/thread.h), Linux's context_switch and switch_mm: a thread with a space
// has it loaded when it runs, unless the core has it loaded already; a kernel thread borrows whatever is loaded
// (enter_lazy_tlb). A core holds a reference to the space it has loaded, let go once it loads another.
#include "arch/preempt.h"
#include "fake_core.h"
#include "mm/address_space.h"
#include "page_table_helpers.h"
#include "sched/thread.h"
#include "test.h"

#include <string.h>

static struct FakeCore core;
static const uint64_t BASE_SLICE = 2'100'000;
static const uint64_t START_NS = 1'000'000'000;

static struct FakePhysical fake;
static struct PageTableMemory tables;
static struct AddressSpace spaces[2];
static size_t spacesMade;
static size_t spacesFreed;
static struct AddressSpaceMemory memory;

static struct AddressSpace *allocateSpace(void *context) {
    (void)context;
    REQUIRE(spacesMade < sizeof(spaces) / sizeof(spaces[0]));
    memset(&spaces[spacesMade], 0, sizeof(spaces[0]));
    return &spaces[spacesMade++];
}

static void freeSpace(void *context, struct AddressSpace *space) {
    (void)context;
    (void)space;
    spacesFreed++;
}

static void referenceBroken(void *context, struct AddressSpace *space, const char *problem) {
    (void)context;
    (void)space;
    (void)problem;
    CHECK(false);
}

static void setUp(void) {
    fakeCoreStart(&core, BASE_SLICE, START_NS);
    fakePhysicalInit(&fake, FAKE_PHYSICAL_PAGES);
    tables = fakePhysicalMemory(&fake);
    uint64_t kernelRoot = 0;
    REQUIRE_EQUAL(pageTableCreate(&tables, &kernelRoot), 0);
    spacesMade = 0;
    spacesFreed = 0;
    memory = (struct AddressSpaceMemory){
        .tables = &tables,
        .kernelRoot = kernelRoot,
        .pages = &tables,
        .allocate = allocateSpace,
        .free = freeSpace,
        .referenceBroken = referenceBroken,
    };
}

// A new space, its creator's reference handed to the thread (threadSetSpace takes its own, so the creator's is let go).
static struct AddressSpace *createSpace(void) {
    struct AddressSpace *space = nullptr;
    REQUIRE_EQUAL(addressSpaceCreate(&memory, &space), 0);
    return space;
}

static int referencesOf(const struct AddressSpace *space) {
    return __atomic_load_n(&space->references.refs, __ATOMIC_RELAXED);
}

// What a thread saw while it ran: the loads so far and the space loaded.
struct Seen {
    unsigned loads;
    struct AddressSpace *loaded;
    int references;
};

static void look(void *argument) {
    struct Seen *seen = argument;
    seen->loads = core.spaceLoads;
    seen->loaded = core.queue.loadedSpace;
    seen->references = seen->loaded != nullptr ? referencesOf(seen->loaded) : 0;
}

// Yields once between two looks.
static void lookTwice(void *argument) {
    struct Seen *seen = argument;
    look(&seen[0]);
    threadYield();
    look(&seen[1]);
}

static struct Thread *make(ThreadFunction *function, void *argument, struct AddressSpace *space) {
    struct Thread *thread = threadMake(&core.queue, function, argument, "t");
    REQUIRE(thread != nullptr);
    if (space != nullptr) {
        threadSetSpace(thread, space);
    }
    return thread;
}

static void runUntilAllExit(void) {
    for (unsigned turn = 0; turn < 100 && !runQueueOnlyIdle(&core.queue); turn++) {
        threadYield();
    }
}

// Added while preemption is held off, so none runs until the test yields: the creator's reference is let go first,
// and the threads' own are the only ones counted.
static void addHeld(struct Thread **threads, size_t count) {
    preemptDisable();
    for (size_t index = 0; index < count; index++) {
        runQueueAdd(&core.queue, threads[index]);
    }
    preemptEnableNoResched();
}

// Loaded once it runs, held by the thread and the core (2); after it exits, the core still holds it, loaded (1).
TEST(aThreadsSpaceIsLoadedWhenItRunsAndKeptByTheCore) {
    setUp();
    struct AddressSpace *space = createSpace();
    struct Seen seen = {};
    struct Thread *thread = make(look, &seen, space);
    addressSpacePut(space);
    addHeld(&thread, 1);
    runUntilAllExit();
    CHECK_EQUAL(seen.loads, 1u);
    CHECK_EQUAL(seen.loaded, space);
    CHECK_EQUAL(seen.references, 2);
    CHECK_EQUAL(core.spaceLoadedLast, space);
    CHECK_EQUAL(core.queue.loadedSpace, space);
    CHECK_EQUAL(referencesOf(space), 1);
    CHECK_EQUAL(spacesFreed, 0u);
}

// Two threads of one space switching between each other: one load, Linux's same-mm switch skipping CR3. Each first
// look comes before either thread exits: both threads and the core hold it (3).
TEST(threadsOfOneSpaceLoadItOnce) {
    setUp();
    struct AddressSpace *space = createSpace();
    struct Seen first[2] = {};
    struct Seen second[2] = {};
    struct Thread *threads[] = {make(lookTwice, first, space), make(lookTwice, second, space)};
    addressSpacePut(space);
    addHeld(threads, 2);
    runUntilAllExit();
    CHECK_EQUAL(first[1].loads, 1u);
    CHECK_EQUAL(second[1].loads, 1u);
    CHECK_EQUAL(core.spaceLoads, 1u);
    CHECK_EQUAL(first[0].references, 3);
    CHECK_EQUAL(second[0].references, 3);
}

// The kernel thread the user thread added, and whether it ran.
static struct Seen kernelSeen;
static bool kernelRan;

static void kernelLook(void *argument) {
    look(argument);
    kernelRan = true;
}

// Looks, adds a kernel thread and yields until it has run, then looks again.
static void lookAroundKernel(void *argument) {
    struct Seen *seen = argument;
    look(&seen[0]);
    runQueueAdd(&core.queue, make(kernelLook, &kernelSeen, nullptr));
    for (unsigned turn = 0; turn < 100 && !kernelRan; turn++) {
        threadYield();
    }
    look(&seen[1]);
}

// A kernel thread between two of one space's turns runs on the space loaded, and loads nothing. The space's entries
// changed before it was loaded, which its first load covers.
TEST(kernelThreadsBorrowTheLoadedSpace) {
    setUp();
    kernelSeen = (struct Seen){};
    kernelRan = false;
    struct AddressSpace *space = createSpace();
    space->tlbGeneration = 5;
    struct Seen user[2] = {};
    struct Thread *thread = make(lookAroundKernel, user, space);
    addressSpacePut(space);
    addHeld(&thread, 1);
    runUntilAllExit();
    REQUIRE(kernelRan);
    CHECK_EQUAL(kernelSeen.loaded, space);
    CHECK_EQUAL(kernelSeen.loads, 1u);
    CHECK_EQUAL(user[1].loads, 1u);
    CHECK_EQUAL(core.spaceLoads, 1u);
}

// A kernel thread raising the borrowed space's generation, as a fault in it on another core does.
static void raiseGeneration(void *argument) {
    (void)argument;
    __atomic_add_fetch(&core.queue.loadedSpace->tlbGeneration, 1, __ATOMIC_RELEASE);
    kernelRan = true;
}

// Looks, adds the raising kernel thread and yields until it has run, then looks again.
static void lookAroundRaise(void *argument) {
    struct Seen *seen = argument;
    look(&seen[0]);
    runQueueAdd(&core.queue, make(raiseGeneration, nullptr, nullptr));
    for (unsigned turn = 0; turn < 100 && !kernelRan; turn++) {
        threadYield();
    }
    look(&seen[1]);
}

// Linux's tlb_gen: a space the core kept loaded whose entries changed meanwhile is loaded again, flushing what the
// TLB held of it, the generation noted.
TEST(aKeptSpaceWhoseEntriesChangedIsLoadedAgain) {
    setUp();
    kernelRan = false;
    struct AddressSpace *space = createSpace();
    struct Seen user[2] = {};
    struct Thread *thread = make(lookAroundRaise, user, space);
    addressSpacePut(space);
    addHeld(&thread, 1);
    runUntilAllExit();
    REQUIRE(kernelRan);
    CHECK_EQUAL(user[0].loads, 1u);
    CHECK_EQUAL(user[1].loads, 2u);
    CHECK_EQUAL(core.queue.loadedGeneration, 1u);
}

// Another space loaded: the first, its thread gone, is let go by the core and freed, after the switch.
TEST(loadingAnotherSpaceLetsTheOldOneGo) {
    setUp();
    struct AddressSpace *first = createSpace();
    struct AddressSpace *second = createSpace();
    struct Seen seenFirst = {};
    struct Seen seenSecond = {};
    struct Thread *thread = make(look, &seenFirst, first);
    addressSpacePut(first);
    addHeld(&thread, 1);
    runUntilAllExit();
    CHECK_EQUAL(spacesFreed, 0u);
    thread = make(look, &seenSecond, second);
    addressSpacePut(second);
    addHeld(&thread, 1);
    runUntilAllExit();
    CHECK_EQUAL(seenSecond.loaded, second);
    CHECK_EQUAL(core.spaceLoads, 2u);
    CHECK_EQUAL(core.spaceLoadedLast, second);
    CHECK_EQUAL(spacesFreed, 1u);
    CHECK_EQUAL(referencesOf(second), 1);
}

// Linux's exit_mm: a thread lets go of its space when it exits, even while another holds its struct; only the core's
// reference is left.
TEST(aThreadLetsGoOfItsSpaceAtExitNotAtItsLastPut) {
    setUp();
    struct AddressSpace *space = createSpace();
    struct Seen seen = {};
    struct Thread *thread = make(look, &seen, space);
    addressSpacePut(space);
    threadGet(thread);
    addHeld(&thread, 1);
    runUntilAllExit();
    CHECK_EQUAL(seen.references, 2);
    CHECK_EQUAL(referencesOf(space), 1);
    threadPut(thread);
    CHECK_EQUAL(referencesOf(space), 1);
    CHECK_EQUAL(spacesFreed, 0u);
}
