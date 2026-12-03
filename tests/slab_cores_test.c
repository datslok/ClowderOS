// The slab with many cores at once (mm/slab.h), on real Windows threads standing in for them: each core with its
// magazines and its buddy cache, the classes' slabs and stores under their locks, a slot's bit set and cleared
// atomically; running out, each core asked to empty its own magazines through smp/call.h.
#include "arch/spinlock.h"
#include "lib/bitmap.h"
#include "mm/slab.h"
#include "smp/call.h"
#include "test.h"
#include "thread_helpers.h"

#include <string.h>

static constexpr unsigned CORES = 8;
static constexpr uint64_t MIB = 1024 * 1024;

// RAM [RAM_BASE, + 2 MiB), its bytes at ram, aligned as an 8-page slab, as slab_test.c's. Less than the cores' blocks,
// magazines and stores at their most, so the cores run out and drain while the others run: about 19,000 drains a run.
static constexpr uint64_t RAM_BASE = 4 * MIB;
static constexpr uint64_t RAM_SIZE = 2 * MIB;
static constexpr uint64_t RAM_ALIGNMENT = PAGE_SIZE << SLAB_MAX_ORDER;
static unsigned char ramBuffer[RAM_SIZE + RAM_ALIGNMENT];
static unsigned char *ram;
static struct Page pages[(RAM_BASE + RAM_SIZE) / PAGE_SIZE];
static struct Buddy buddy;
static struct BuddyCache buddyCaches[CORES];
static struct Slab slab;
static struct SlabMagazines magazines[CORES];
static struct SpinNodes nodes[CORES];
static struct Random generators[CORES];
static thread_local unsigned threadCore;

static unsigned currentCore(void) {
    return threadCore;
}

static unsigned coreOf(void *) {
    return threadCore;
}

static void *reach(void *, uint64_t physical) {
    return ram + (physical - RAM_BASE);
}

static bool physicalOf(void *, const void *address, uint64_t *physical) {
    const unsigned char *byte = address;
    if (byte < ram || byte >= ram + RAM_SIZE) {
        return false;
    }
    *physical = RAM_BASE + (uint64_t)(byte - ram);
    return true;
}

static unsigned buddyBadFrees;
static unsigned badFrees;
static unsigned corruptLinks;

static void countBuddyBadFree(void *, uint64_t, unsigned, enum BuddyBadFree) {
    __atomic_add_fetch(&buddyBadFrees, 1, __ATOMIC_RELAXED);
}

static void countBadFree(void *, const void *, enum SlabBadFree) {
    __atomic_add_fetch(&badFrees, 1, __ATOMIC_RELAXED);
}

static void countCorruptLink(void *, const void *, const void *) {
    __atomic_add_fetch(&corruptLinks, 1, __ATOMIC_RELAXED);
}

// Each core its own generator, as the kernel's: a new slab's shuffle draws from it under its class's lock only.
static struct Random *generatorNow(void *) {
    return &generators[threadCore];
}

// The call-function interrupt between cores: a send marks the core's flag, which the core answers between steps and
// while it waits, as a core with interrupts on would. Once the threads have ended, the test's own thread asks each core
// in turn, as the core itself.
static struct SmpCalls calls;
static struct SmpCallRequest requests[CORES];
static constexpr size_t CORE_WORDS = (CORES + BITMAP_WORD_BITS - 1) / BITMAP_WORD_BITS;
static uint64_t callWords[2 * CORES * CORE_WORDS];
static uint64_t online[CORE_WORDS];
static uint32_t apicIds[CORES];
static bool asked[CORES];
static bool coresRunning;
static unsigned drains;

static void answerIfAsked(void) {
    if (__atomic_exchange_n(&asked[threadCore], false, __ATOMIC_ACQUIRE)) {
        smpCallAnswer(&calls, threadCore);
    }
}

static void sendCall(uint32_t apicId) {
    __atomic_store_n(&asked[apicId], true, __ATOMIC_RELEASE);
}

static void relaxAnswering(void) {
    answerIfAsked();
    testThreadYield();
}

static const struct SmpCallOps CALL_OPS = {.send = sendCall, .relax = relaxAnswering};

static void drainCall(void *) {
    slabDrainThisCore(&slab);
}

static void drainOthers(void *) {
    if (__atomic_load_n(&coresRunning, __ATOMIC_ACQUIRE)) {
        __atomic_add_fetch(&drains, 1, __ATOMIC_RELAXED);
        smpCallMany(&calls, threadCore, online, drainCall, nullptr);
        return;
    }
    unsigned caller = threadCore;
    for (unsigned core = 0; core < CORES; core++) {
        threadCore = core;
        if (core != caller) {
            slabDrainThisCore(&slab);
        }
    }
    threadCore = caller;
}

static void startCalls(void) {
    memset(callWords, 0, sizeof(callWords));
    memset(online, 0, sizeof(online));
    memset(asked, 0, sizeof(asked));
    for (unsigned core = 0; core < CORES; core++) {
        bitmapSet(online, core);
        apicIds[core] = core;
    }
    calls = (struct SmpCalls){.ops = &CALL_OPS, .online = online, .apicIds = apicIds, .possible = CORES};
    smpCallInit(&calls, requests, callWords);
    coresRunning = false;
    drains = 0;
}

static void start(void) {
    spinLockUseCores(&(struct SpinCores){.nodes = nodes, .count = CORES, .thisCore = currentCore});
    ram = ramBuffer + (RAM_ALIGNMENT - (uintptr_t)ramBuffer % RAM_ALIGNMENT) % RAM_ALIGNMENT;
    const struct BootMemoryRegion regions[] = {{.base = RAM_BASE, .length = RAM_SIZE, .type = BOOT_MEMORY_USABLE}};
    memset(pages, 0, sizeof(pages));
    memset(buddyCaches, 0, sizeof(buddyCaches));
    memset(magazines, 0, sizeof(magazines));
    pageArrayInit(pages, regions, 1);
    const struct BuddySetup buddySetup = {.pages = pages,
                                          .records = pageArrayRecords(regions, 1),
                                          .reach = reach,
                                          .badFree = countBuddyBadFree,
                                          .caches = buddyCaches,
                                          .cacheCount = CORES,
                                          .core = coreOf,
                                          .cacheBatch = 15,
                                          .cacheHigh = 60};
    buddyInit(&buddy, &buddySetup);
    buddyAdd(&buddy, RAM_BASE, RAM_BASE + RAM_SIZE);
    for (unsigned core = 0; core < CORES; core++) {
        const uint8_t seed[RANDOM_SEED_SIZE] = {(uint8_t)core};
        randomSeed(&generators[core], seed);
    }
    const struct SlabSetup slabSetup = {.buddy = &buddy,
                                        .reach = reach,
                                        .physicalOf = physicalOf,
                                        .badFree = countBadFree,
                                        .corruptLink = countCorruptLink,
                                        .random = generatorNow,
                                        .cores = CORES,
                                        .magazines = magazines,
                                        .magazineCount = CORES,
                                        .core = coreOf,
                                        .drainOthers = drainOthers};
    slabInit(&slab, &slabSetup);
    startCalls();
    buddyBadFrees = 0;
    badFrees = 0;
    corruptLinks = 0;
}

// A fixed sequence a core (xorshift), so a run is the same from one to the next but for the threads' timing.
static uint32_t nextRandom(uint32_t *state) {
    *state ^= *state << 13;
    *state ^= *state >> 17;
    *state ^= *state << 5;
    return *state;
}

// Each block carries its owner and number at both ends: a slot handed to two cores at once, or a link or magazine
// written into a slot in use, breaks one of them.
static constexpr unsigned STEPS_A_CORE = 200'000;
static constexpr unsigned HELD_MOST = 64;
static constexpr size_t SIZES[] = {8, 24, 64, 96, 150, 256, 700, 1024, 3000, 8192, 20000};
static unsigned brokenBlocks;
static unsigned finished;

struct Held {
    uint64_t *block;
    size_t size;
    uint64_t mark;
};

// The last word's mark is the first's negation; an 8-byte block has only the first.
static uint64_t *lastWord(struct Held *held) {
    return held->size >= 2 * sizeof(uint64_t) ? &held->block[held->size / sizeof(uint64_t) - 1] : nullptr;
}

static void markBlock(struct Held *held) {
    held->block[0] = held->mark;
    if (lastWord(held) != nullptr) {
        *lastWord(held) = ~held->mark;
    }
}

static void checkAndFree(struct Held *held) {
    if (held->block[0] != held->mark || (lastWord(held) != nullptr && *lastWord(held) != ~held->mark)) {
        __atomic_add_fetch(&brokenBlocks, 1, __ATOMIC_RELAXED);
    }
    slabFree(&slab, held->block);
}

static void churn(void *argument) {
    threadCore = (unsigned)(uintptr_t)argument;
    uint32_t state = 0x9e3779b9u * (threadCore + 1);
    struct Held held[HELD_MOST];
    unsigned count = 0;
    for (unsigned step = 0; step < STEPS_A_CORE; step++) {
        uint32_t choice = nextRandom(&state);
        if (count == HELD_MOST || (count != 0 && choice % 2 == 0)) {
            unsigned index = (choice >> 8) % count;
            checkAndFree(&held[index]);
            held[index] = held[--count];
            continue;
        }
        size_t size = SIZES[(choice >> 8) % (sizeof(SIZES) / sizeof(SIZES[0]))];
        answerIfAsked();
        uint64_t *block = slabAllocate(&slab, size, GFP_KERNEL);
        if (block != nullptr) {
            held[count] = (struct Held){.block = block, .size = size, .mark = (uint64_t)threadCore << 32 | step};
            markBlock(&held[count]);
            count++;
        }
    }
    while (count > 0) {
        checkAndFree(&held[--count]);
    }
    __atomic_add_fetch(&finished, 1, __ATOMIC_RELEASE);
    while (__atomic_load_n(&finished, __ATOMIC_ACQUIRE) < CORES) {
        relaxAnswering();
    }
}

// Every core churning at once: every block whole, no good free refused, no link broken; after all is freed and drained,
// every page the buddy's.
static void churnOnEveryCore(void) {
    brokenBlocks = 0;
    finished = 0;
    coresRunning = true;
    struct TestThread *threads[CORES];
    for (unsigned core = 0; core < CORES; core++) {
        REQUIRE((threads[core] = testThreadStart(churn, (void *)(uintptr_t)core)) != nullptr);
    }
    for (unsigned core = 0; core < CORES; core++) {
        REQUIRE(testThreadJoin(threads[core]));
    }
    coresRunning = false;
    CHECK_EQUAL(brokenBlocks, 0u);
    CHECK_EQUAL(badFrees, 0u);
    CHECK_EQUAL(buddyBadFrees, 0u);
    CHECK_EQUAL(corruptLinks, 0u);
    // The magazines are slots too, counted as used until drained.
    slabDrain(&slab);
    for (unsigned class = 0; class < SLAB_CLASSES; class++) {
        CHECK_EQUAL(slabSlotsUsed(&slab, class), 0);
    }
    CHECK_EQUAL(slabPages(&slab), 0u);
    CHECK_EQUAL(buddyFreePages(&buddy), RAM_SIZE / PAGE_SIZE);
}

// The cores run out, and each drain asks the others to empty their own magazines while they churn.
TEST(theSlabServesEveryCoreAtOnceRunningOut) {
    start();
    churnOnEveryCore();
    CHECK(drains > 0);
}

// Without magazines every request and free goes to the class's slabs under its lock.
TEST(theSlabWithoutMagazinesServesEveryCoreAtOnce) {
    start();
    slab.setup.magazineCount = 0;
    churnOnEveryCore();
}

// Two cores freeing one slot at once: one free is taken, the other refused as a double free.
static void *contested;
static unsigned arrived;
static unsigned round;

static void freeContested(void *argument) {
    threadCore = (unsigned)(uintptr_t)argument;
    for (unsigned turn = 1; turn <= 200; turn++) {
        while (__atomic_load_n(&round, __ATOMIC_ACQUIRE) != turn) {
        }
        slabFree(&slab, contested);
        __atomic_add_fetch(&arrived, 1, __ATOMIC_RELEASE);
    }
}

TEST(twoCoresFreeingOneSlotAtOnceAreCaughtAsADoubleFree) {
    start();
    round = 0;
    struct TestThread *threads[2];
    for (unsigned index = 0; index < 2; index++) {
        REQUIRE((threads[index] = testThreadStart(freeContested, (void *)(uintptr_t)(index + 1))) != nullptr);
    }
    for (unsigned turn = 1; turn <= 200; turn++) {
        contested = slabAllocate(&slab, 64, GFP_KERNEL);
        REQUIRE(contested != nullptr);
        arrived = 0;
        __atomic_store_n(&round, turn, __ATOMIC_RELEASE);
        TEST_WAIT_FOR(__atomic_load_n(&arrived, __ATOMIC_ACQUIRE) == 2);
        REQUIRE_EQUAL(badFrees, turn);
    }
    REQUIRE(testThreadJoin(threads[0]));
    REQUIRE(testThreadJoin(threads[1]));
    CHECK_EQUAL(slabSlotsUsed(&slab, 3), 0);
}
