// The switch between address spaces (sched/thread.h), Linux's context_switch and switch_mm: a thread with a space
// has it loaded when it runs, unless the core has it loaded already; a kernel thread borrows whatever is loaded
// (enter_lazy_tlb). A core holds a reference to the space it has loaded, let go once it loads another, or once the
// space's last user is gone and the core is sent off it (Linux's freed_tables flush, to init_mm), or an unmap on
// another core freed tables (runQueueTablesFreed).
#include "arch/preempt.h"
#include "fake_core.h"
#include "lib/bitmap.h"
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
static uint64_t spaceCores[2][1];
static size_t spacesMade;
static size_t spacesFreed;
static struct AddressSpaceMemory memory;

static struct AddressSpace *allocateSpace(void *context) {
    (void)context;
    REQUIRE(spacesMade < sizeof(spaces) / sizeof(spaces[0]));
    memset(&spaces[spacesMade], 0, sizeof(spaces[0]));
    memset(spaceCores[spacesMade], 0, sizeof(spaceCores[0]));
    spaces[spacesMade].cores = spaceCores[spacesMade];
    return &spaces[spacesMade++];
}

// The kernel's, on its one core: interrupts off there, as the call-function interrupt runs it.
static void leaveCores(void *context, struct AddressSpace *space) {
    (void)context;
    runQueueLeaveSpace(&core.queue, space);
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
        .leaveCores = leaveCores,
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

static int usersOf(const struct AddressSpace *space) {
    return __atomic_load_n(&space->users.refs, __ATOMIC_RELAXED);
}

// What a thread saw while it ran: the loads so far, the space loaded, its counts and whether it had this core marked.
struct Seen {
    unsigned loads;
    struct AddressSpace *loaded;
    int users;
    int references;
    bool marked;
};

static void look(void *argument) {
    struct Seen *seen = argument;
    seen->loads = core.spaceLoads;
    seen->loaded = core.queue.loadedSpace;
    if (seen->loaded != nullptr) {
        seen->users = usersOf(seen->loaded);
        seen->references = referencesOf(seen->loaded);
        seen->marked = bitmapTest(seen->loaded->cores, core.queue.number);
    }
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

// Loaded once it runs, its one user the thread, its struct held by the users together and by the core (2), the core
// marked in it (mm_cpumask). The thread's exit is its last user's: the core is sent off it to the kernel's tables, its
// mark cleared, and the space freed at once.
TEST(aThreadsSpaceIsLoadedWhenItRunsAndFreedAtItsExit) {
    setUp();
    struct AddressSpace *space = createSpace();
    struct Seen seen = {};
    struct Thread *thread = make(look, &seen, space);
    addressSpacePut(space);
    addHeld(&thread, 1);
    runUntilAllExit();
    CHECK_EQUAL(seen.loads, 1u);
    CHECK_EQUAL(seen.loaded, space);
    CHECK_EQUAL(seen.users, 1);
    CHECK_EQUAL(seen.references, 2);
    CHECK(seen.marked);
    CHECK_EQUAL(core.spaceLoadedLast, space);
    CHECK_EQUAL(core.queue.loadedSpace, (struct AddressSpace *)nullptr);
    CHECK_EQUAL(core.kernelLoads, 1u);
    CHECK_EQUAL(core.kernelRootLoaded, memory.kernelRoot);
    CHECK(!bitmapTest(space->cores, core.queue.number));
    CHECK_EQUAL(spacesFreed, 1u);
}

// A space with a user left stays loaded after its thread exits, for a kernel thread to borrow (lazy); the last user's
// put sends the core off it then.
TEST(aCoreKeepingASpaceLeavesItAtItsLastUsersPut) {
    setUp();
    struct AddressSpace *space = createSpace();
    struct Seen seen = {};
    struct Thread *thread = make(look, &seen, space);
    addHeld(&thread, 1);
    runUntilAllExit();
    CHECK_EQUAL(core.queue.loadedSpace, space);
    CHECK_EQUAL(core.kernelLoads, 0u);
    CHECK_EQUAL(referencesOf(space), 2);
    addressSpacePut(space);
    CHECK_EQUAL(core.queue.loadedSpace, (struct AddressSpace *)nullptr);
    CHECK_EQUAL(core.kernelLoads, 1u);
    CHECK_EQUAL(spacesFreed, 1u);
}

// Two threads of one space switching between each other: one load, Linux's same-mm switch skipping CR3. Each first
// look comes before either thread exits: both threads are its users, the struct held by them as one and the core.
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
    CHECK_EQUAL(first[0].users, 2);
    CHECK_EQUAL(second[0].users, 2);
    CHECK_EQUAL(first[0].references, 2);
    CHECK_EQUAL(second[0].references, 2);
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

// Another space loaded: the core lets the first go after the switch, though a user keeps it, but stays marked in it, as
// Linux's x86 (no write to a shared line at each switch). Sent off it at its last user's put, the core only clears its
// mark: nothing to load.
TEST(loadingAnotherSpaceLetsTheOldOneGoItsMarkKept) {
    setUp();
    struct AddressSpace *first = createSpace();
    struct AddressSpace *second = createSpace();
    struct Seen seenFirst = {};
    struct Seen seenSecond = {};
    struct Thread *thread = make(look, &seenFirst, first);
    addHeld(&thread, 1);
    runUntilAllExit();
    thread = make(look, &seenSecond, second);
    addressSpacePut(second);
    addHeld(&thread, 1);
    runUntilAllExit();
    CHECK_EQUAL(seenSecond.loaded, second);
    CHECK_EQUAL(core.spaceLoads, 2u);
    CHECK_EQUAL(core.spaceLoadedLast, second);
    CHECK_EQUAL(referencesOf(first), 1);
    CHECK(bitmapTest(first->cores, core.queue.number));
    unsigned kernelLoads = core.kernelLoads;
    addressSpacePut(first);
    CHECK_EQUAL(core.kernelLoads, kernelLoads);
    CHECK(!bitmapTest(first->cores, core.queue.number));
    CHECK_EQUAL(spacesFreed, 2u);
}

// Linux's flush_tlb_func for freed tables on a lazy core: the space a kernel thread borrows is left for the kernel's
// tables, the core's reference dropped and its mark cleared, so the last user's put has no core to send off.
TEST(aLazyCoreLeavesASpaceWhoseTablesWereFreed) {
    setUp();
    struct AddressSpace *space = createSpace();
    struct Seen seen = {};
    struct Thread *thread = make(look, &seen, space);
    addHeld(&thread, 1);
    runUntilAllExit();
    REQUIRE_EQUAL(core.queue.loadedSpace, space);
    runQueueTablesFreed(&core.queue, space, 1);
    CHECK_EQUAL(core.queue.loadedSpace, (struct AddressSpace *)nullptr);
    CHECK_EQUAL(core.kernelLoads, 1u);
    CHECK_EQUAL(core.kernelRootLoaded, memory.kernelRoot);
    CHECK(!bitmapTest(space->cores, core.queue.number));
    CHECK_EQUAL(referencesOf(space), 1);
    addressSpacePut(space);
    CHECK_EQUAL(core.kernelLoads, 1u);
    CHECK_EQUAL(spacesFreed, 1u);
}

// A core marked in a space it no longer has loaded only clears its mark: nothing loaded, the other space kept.
TEST(aCoreWithAnotherSpaceOnlyClearsItsMarkWhenTablesAreFreed) {
    setUp();
    struct AddressSpace *first = createSpace();
    struct AddressSpace *second = createSpace();
    struct Seen seen[2] = {};
    struct Thread *thread = make(look, &seen[0], first);
    addHeld(&thread, 1);
    runUntilAllExit();
    thread = make(look, &seen[1], second);
    addHeld(&thread, 1);
    runUntilAllExit();
    REQUIRE(bitmapTest(first->cores, core.queue.number));
    unsigned loads = core.spaceLoads;
    runQueueTablesFreed(&core.queue, first, 1);
    CHECK(!bitmapTest(first->cores, core.queue.number));
    CHECK_EQUAL(core.spaceLoads, loads);
    CHECK_EQUAL(core.kernelLoads, 0u);
    CHECK_EQUAL(core.queue.loadedSpace, second);
    CHECK(bitmapTest(second->cores, core.queue.number));
    addressSpacePut(first);
    addressSpacePut(second);
}

// What a thread of the space saw when another core freed its tables: the loads after the call at the new generation,
// and after a second call at an older one.
struct Running {
    unsigned before;
    unsigned afterNew;
    unsigned afterOld;
    uint64_t generation;
    struct AddressSpace *loaded;
    bool marked;
};

static void tablesFreedWhileRunning(void *argument) {
    struct Running *running = argument;
    struct AddressSpace *space = core.queue.loadedSpace;
    running->before = core.spaceLoads;
    uint64_t generation = __atomic_add_fetch(&space->tlbGeneration, 1, __ATOMIC_RELEASE);
    runQueueTablesFreed(&core.queue, space, generation);
    running->afterNew = core.spaceLoads;
    runQueueTablesFreed(&core.queue, space, generation - 1);
    running->afterOld = core.spaceLoads;
    running->generation = core.queue.loadedGeneration;
    running->loaded = core.queue.loadedSpace;
    running->marked = bitmapTest(space->cores, core.queue.number);
}

// A core running the space when another frees its tables keeps it, loaded again at the new generation: a full flush,
// as its own TLB may hold entries the freed tables gave. A call for a generation it has already loaded loads nothing.
TEST(aCoreRunningTheSpaceReloadsItWhenTablesAreFreed) {
    setUp();
    struct AddressSpace *space = createSpace();
    struct Running running = {};
    struct Thread *thread = make(tablesFreedWhileRunning, &running, space);
    addressSpacePut(space);
    addHeld(&thread, 1);
    runUntilAllExit();
    CHECK_EQUAL(running.before, 1u);
    CHECK_EQUAL(running.afterNew, 2u);
    CHECK_EQUAL(running.afterOld, 2u);
    CHECK_EQUAL(running.generation, 1u);
    CHECK_EQUAL(running.loaded, space);
    CHECK(running.marked);
    CHECK_EQUAL(spacesFreed, 1u);
}

// Linux's exit_mm: a thread lets go of its space when it exits, even while another holds the thread's struct.
TEST(aThreadLetsGoOfItsSpaceAtExitNotAtItsLastPut) {
    setUp();
    struct AddressSpace *space = createSpace();
    struct Seen seen = {};
    struct Thread *thread = make(look, &seen, space);
    addressSpacePut(space);
    threadGet(thread);
    addHeld(&thread, 1);
    runUntilAllExit();
    CHECK_EQUAL(seen.users, 1);
    CHECK_EQUAL(spacesFreed, 1u);
    threadPut(thread);
    CHECK_EQUAL(spacesFreed, 1u);
}
