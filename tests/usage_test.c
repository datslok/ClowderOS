// What a process has used: the pages it holds and their peak (mm/address_space.h), page faults and thread switches
// counted, and getrusage(2) telling them, against Linux master's (Dec 2026) kernel/sys.c, mm_account_fault, __schedule
// and get_mm_hiwater_rss.
#include "fake_core.h"
#include "lib/errno.h"
#include "mm/madvise.h"
#include "mm/mmap.h"
#include "region_pages_helpers.h"
#include "sched/wait.h"
#include "syscall/fault.h"
#include "syscall/handlers.h"

#include <string.h>

static constexpr uint64_t KERNEL_ADDRESS = 0xffff800000000000;
static constexpr uint64_t START_NS = 1'000'000'000;
static constexpr uint64_t BASE_SLICE = 2'100'000;
static constexpr uint64_t MS = 1'000'000;

static struct FakeCore core;

TEST(onlyAPageOfItsOwnIsHeld) {
    struct AddressSpace *space = spaceWith(3, RW);
    REQUIRE_EQUAL(addressSpaceFault(space, page(0), READ_FAULT), FAULT_HANDLED);
    CHECK_EQUAL(space->heldPages, 0u);
    writePage(space, 0, 1);
    CHECK_EQUAL(space->heldPages, 1u);
    writePage(space, 1, 1);
    CHECK_EQUAL(space->heldPages, 2u);
    writePage(space, 1, 1);
    CHECK_EQUAL(space->heldPages, 2u);
    finish(space);
}

TEST(theLoadersPagesAreHeld) {
    struct AddressSpace *space = spaceWith(3, RW);
    REQUIRE_EQUAL(addressSpaceMapZeroed(space, HERE, 2 * PAGE_SIZE, PAGE_WRITE), 0);
    CHECK_EQUAL(space->heldPages, 2u);
    finish(space);
}

TEST(thePeakStaysWhenPagesGo) {
    struct AddressSpace *space = spaceWith(8, RW);
    for (uint64_t index = 0; index < 5; index++) {
        writePage(space, index, 1);
    }
    CHECK_EQUAL(addressSpacePeakPages(space), 5u);
    REQUIRE_EQUAL(addressSpaceUnmap(space, page(0), 2 * PAGE_SIZE), 0);
    REQUIRE_EQUAL(addressSpaceDropPages(space, page(2), PAGE_SIZE), 0);
    CHECK_EQUAL(space->heldPages, 2u);
    CHECK_EQUAL(addressSpacePeakPages(space), 5u);
    for (uint64_t index = 2; index < 8; index++) {
        writePage(space, index, 1);
    }
    CHECK_EQUAL(addressSpacePeakPages(space), 6u);
    finish(space);
}

// All memory written, so the drop finds no page to note its batch in and goes 16 at a time.
TEST(pagesDroppedInBatchesAreEachCountedOnce) {
    struct AddressSpace *space = spaceWith(FAKE_PHYSICAL_PAGES, RW);
    uint64_t written = 0;
    while (addressSpaceFault(space, page(written), WRITE_FAULT) == FAULT_HANDLED) {
        written++;
    }
    REQUIRE(written > 32);
    CHECK_EQUAL(space->heldPages, written);
    REQUIRE_EQUAL(addressSpaceDropPages(space, HERE, FAKE_PHYSICAL_PAGES * PAGE_SIZE), 0);
    CHECK_EQUAL(space->heldPages, 0u);
    CHECK_EQUAL(addressSpacePeakPages(space), written);
    finish(space);
}

// Linux's __get_user_pages faults only where follow_page_mask finds no page with the rights.
TEST(populatingCountsOnlyThePagesNotThere) {
    struct AddressSpace *space = spaceWith(3, RW);
    writePage(space, 0, 1);
    REQUIRE_EQUAL(addressSpaceFault(space, page(1), READ_FAULT), FAULT_HANDLED);
    CHECK_EQUAL(mmapPopulate(space, HERE, 3 * PAGE_SIZE), 2u);
    CHECK_EQUAL(mmapPopulate(space, HERE, 3 * PAGE_SIZE), 0u);
    finish(space);
}

TEST(madvisePopulatingCountsThePagesUpToAnError) {
    struct AddressSpace *space = spaceWith(3, RW);
    writePage(space, 0, 1);
    uint64_t faults = 10;
    CHECK_EQUAL(madviseRange(space, HERE, 3 * PAGE_SIZE, MADV_POPULATE_READ, &faults), 0);
    CHECK_EQUAL(faults, 12u);
    CHECK_EQUAL(madviseRange(space, HERE, 3 * PAGE_SIZE, MADV_POPULATE_READ, &faults), 0);
    CHECK_EQUAL(faults, 12u);
    CHECK_EQUAL(madviseRange(space, HERE, 4 * PAGE_SIZE, MADV_POPULATE_WRITE, &faults), -ENOMEM);
    CHECK_EQUAL(faults, 14u);
    finish(space);
}

TEST(populatingPastTheEndOfMemoryCountsThePagesGot) {
    struct AddressSpace *space = spaceWith(FAKE_PHYSICAL_PAGES, RW);
    uint64_t faults = 0;
    CHECK_EQUAL(madviseRange(space, HERE, FAKE_PHYSICAL_PAGES * PAGE_SIZE, MADV_POPULATE_WRITE, &faults), -ENOMEM);
    CHECK(faults > 0);
    CHECK_EQUAL(faults, space->heldPages);
    finish(space);
}

// A stale TLB entry's fault counts, a refused one does not.
TEST(aThreadCountsTheFaultsItGotPast) {
    fakeCoreStart(&core, BASE_SLICE, START_NS);
    struct AddressSpace *space = spaceWith(1, RW);
    CHECK_EQUAL(faultUserMemory(space, HERE, WRITE_FAULT, true), FAULT_HANDLED);
    CHECK_EQUAL(currentThread()->minorFaults, 1u);
    CHECK_EQUAL(faultUserMemory(space, HERE, WRITE_FAULT | PAGE_FAULT_PROTECTION, true), FAULT_HANDLED);
    CHECK_EQUAL(currentThread()->minorFaults, 2u);
    CHECK_EQUAL(faultUserMemory(space, page(1), WRITE_FAULT, true), FAULT_MAP_ERROR);
    CHECK_EQUAL(currentThread()->minorFaults, 2u);
    finish(space);
}

static struct InterruptFrame callWith(uint64_t first, uint64_t second, uint64_t third, uint64_t fourth) {
    return (struct InterruptFrame){.rdi = first, .rsi = second, .rdx = third, .r10 = fourth};
}

TEST(populatingByCallCountsForTheThread) {
    fakeCoreStart(&core, BASE_SLICE, START_NS);
    struct AddressSpace *space = spaceWith(2, RW);
    space->mmapBase = 0x7fff00000000;
    currentThread()->space = space;
    struct InterruptFrame frame = callWith(HERE, 2 * PAGE_SIZE, MADV_POPULATE_WRITE, 0);
    CHECK_EQUAL(sysMadvise(&frame), 0);
    CHECK_EQUAL(currentThread()->minorFaults, 2u);
    frame = callWith(0, 3 * PAGE_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_POPULATE);
    CHECK(sysMmap(&frame) > 0);
    CHECK_EQUAL(currentThread()->minorFaults, 5u);
    currentThread()->space = nullptr;
    finish(space);
}

static void checkSwitches(const struct Thread *thread, uint64_t voluntary, uint64_t involuntary) {
    CHECK_EQUAL(thread->voluntarySwitches, voluntary);
    CHECK_EQUAL(thread->involuntarySwitches, involuntary);
}

// Both queued before either runs; held, so their counts outlive them.
static void startTwo(struct Thread **threads, ThreadFunction *first, ThreadFunction *second) {
    threads[0] = threadMake(&core.queue, first, nullptr, "first");
    threads[1] = threadMake(&core.queue, second, nullptr, "second");
    REQUIRE(threads[0] != nullptr && threads[1] != nullptr);
    preemptDisable();
    for (size_t index = 0; index < 2; index++) {
        threadGet(threads[index]);
        runQueueAdd(&core.queue, threads[index]);
    }
    preemptEnableNoResched();
    threadYield();
    CHECK(runQueueOnlyIdle(&core.queue));
}

static void yieldOnce(void *) {
    threadYield();
}

// Linux counts a yield as involuntary, as the thread could still run; its end as voluntary.
TEST(aYieldIsAnInvoluntarySwitch) {
    fakeCoreStart(&core, BASE_SLICE, START_NS);
    struct Thread *threads[2];
    startTwo(threads, yieldOnce, yieldOnce);
    for (size_t index = 0; index < 2; index++) {
        checkSwitches(threads[index], 1, 1);
        threadPut(threads[index]);
    }
}

static void yieldAlone(void *) {
    threadYield();
    checkSwitches(currentThread(), 0, 0);
}

TEST(aYieldWithNoOneToTakeTheCoreIsNoSwitch) {
    fakeCoreStart(&core, BASE_SLICE, START_NS);
    struct Thread *thread = threadMake(&core.queue, yieldAlone, nullptr, "alone");
    REQUIRE(thread != nullptr);
    runQueueAdd(&core.queue, thread);
    CHECK(runQueueOnlyIdle(&core.queue));
}

static struct WaitQueue waitQueue;

// About to sleep, its state already set, when its slice ends: it still wanted the core. Then it sleeps.
static void preemptedThenAsleep(void *) {
    struct WaitEntry entry;
    waitEntryInit(&entry);
    waitPrepare(&waitQueue, &entry, THREAD_UNINTERRUPTIBLE);
    core.nowNs += 10 * MS;
    fakeCoreTimerInterrupt();
    checkSwitches(currentThread(), 0, 1);
    threadSchedule();
    waitFinish(&waitQueue, &entry);
    checkSwitches(currentThread(), 1, 1);
}

static void endAtOnce(void *) {}

TEST(aSleepIsAVoluntarySwitchAndAPreemptionIsNot) {
    fakeCoreStart(&core, BASE_SLICE, START_NS);
    waitQueueInit(&waitQueue);
    struct Thread *threads[2];
    startTwo(threads, preemptedThenAsleep, endAtOnce);
    checkSwitches(threads[0], 1, 1);
    wakeUp(&waitQueue);
    checkSwitches(threads[0], 2, 1);
    threadPut(threads[0]);
    threadPut(threads[1]);
}

// struct rusage as include/uapi/linux/resource.h lays it out, 18 words: the two times in seconds and microseconds, the
// peak in KiB, three unused, minor and major faults, swaps, blocks read and written, three unused, the switches.
static constexpr size_t RUSAGE_WORDS = 18;

static int64_t callRusage(uint64_t who, uint64_t to) {
    struct InterruptFrame frame = callWith(who, to, 0, 0);
    return sysGetrusage(&frame);
}

TEST(getrusageTellsWhatTheProcessUsed) {
    fakeCoreStart(&core, BASE_SLICE, START_NS);
    CHECK_EQUAL(syscallHandlers[98], sysGetrusage);
    struct AddressSpace *space = spaceWith(3, RW);
    for (uint64_t index = 0; index < 3; index++) {
        writePage(space, index, 1);
    }
    REQUIRE_EQUAL(addressSpaceUnmap(space, page(0), PAGE_SIZE), 0);
    struct Thread *thread = currentThread();
    thread->space = space;
    thread->fair.sumExecRuntime = 5'000 * MS;
    thread->userCycles.balance = 2 * (3'000 * MS + 250'000);
    thread->minorFaults = 7;
    thread->voluntarySwitches = 8;
    thread->involuntarySwitches = 9;
    static const int64_t EXPECTED[RUSAGE_WORDS] = {3, 250, 1, 999'750, 12, 0, 0, 0, 7, 0, 0, 0, 0, 0, 0, 0, 8, 9};
    // RUSAGE_SELF and RUSAGE_THREAD; who is an int, so the register's upper half does not count.
    static const uint64_t WHO[] = {0, 1, 1ull << 32};
    for (size_t asked = 0; asked < sizeof WHO / sizeof WHO[0]; asked++) {
        int64_t words[RUSAGE_WORDS + 1];
        memset(words, 0xff, sizeof words);
        CHECK_EQUAL(callRusage(WHO[asked], (uint64_t)(uintptr_t)words), 0);
        for (size_t index = 0; index < RUSAGE_WORDS; index++) {
            CHECK_EQUAL(words[index], EXPECTED[index]);
        }
        CHECK_EQUAL(words[RUSAGE_WORDS], -1);
    }
    // RUSAGE_CHILDREN: none yet.
    int64_t words[RUSAGE_WORDS];
    memset(words, 0xff, sizeof words);
    CHECK_EQUAL(callRusage(UINT32_MAX, (uint64_t)(uintptr_t)words), 0);
    for (size_t index = 0; index < RUSAGE_WORDS; index++) {
        CHECK_EQUAL(words[index], 0);
    }
    thread->space = nullptr;
    finish(space);
}

// RUSAGE_BOTH, -2, is the kernel's own. Whose comes before the address.
TEST(getrusageRefusesAsLinux) {
    fakeCoreStart(&core, BASE_SLICE, START_NS);
    CHECK_EQUAL(callRusage(2, KERNEL_ADDRESS), (int64_t)-EINVAL);
    CHECK_EQUAL(callRusage((uint64_t)-2, KERNEL_ADDRESS), (int64_t)-EINVAL);
    CHECK_EQUAL(callRusage((uint64_t)-1, KERNEL_ADDRESS), (int64_t)-EFAULT);
}
