#include "arch/interrupt_flag.h"
#include "mm/slab.h"
#include "stress_helpers.h"
#include "test.h"

#include <string.h>

static constexpr uint64_t MIB = 1024 * 1024;

// RAM [RAM_BASE, + 8 MiB), its bytes at ram, aligned as an 8-page slab as the direct map keeps physical alignment:
// Windows' objects align at most to 8 KiB, so ram starts inside a bigger buffer. The per-page array in another.
static constexpr uint64_t RAM_BASE = 4 * MIB;
static constexpr uint64_t RAM_SIZE = 8 * MIB;
static constexpr uint64_t RAM_ALIGNMENT = PAGE_SIZE << SLAB_MAX_ORDER;
static unsigned char ramBuffer[RAM_SIZE + RAM_ALIGNMENT];
static unsigned char *ram;
static struct Page pages[(RAM_BASE + RAM_SIZE) / PAGE_SIZE];
static struct Buddy buddy;
static struct Slab slab;

#define COUNT(array) (sizeof(array) / sizeof((array)[0]))

static void *reach(void *, uint64_t physical) {
    REQUIRE(physical >= RAM_BASE && physical - RAM_BASE < RAM_SIZE);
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

static void buddyBadFree(void *, uint64_t, unsigned, enum BuddyBadFree) {
    REQUIRE(!"the slab gave the buddy a bad free");
}

// The bad frees told, the last one's reason kept.
static unsigned badFrees;
static enum SlabBadFree lastBadFree;

static void recordBadFree(void *, const void *, enum SlabBadFree why) {
    badFrees++;
    lastBadFree = why;
}

// The generator the slab draws from, seeded with zeros; the corrupt links it was told of.
static struct Random generator;
static unsigned corruptLinks;

static struct Random *generatorNow(void *) {
    return &generator;
}

static void recordCorruptLink(void *, const void *, const void *) {
    corruptLinks++;
}

// The buddy over the RAM and the slab over it, sized for cores, zeroing only when asked.
static void startFor(unsigned cores) {
    ram = ramBuffer + (RAM_ALIGNMENT - (uintptr_t)ramBuffer % RAM_ALIGNMENT) % RAM_ALIGNMENT;
    const struct BootMemoryRegion regions[] = {{.base = RAM_BASE, .length = RAM_SIZE, .type = BOOT_MEMORY_USABLE}};
    memset(pages, 0, sizeof(pages));
    pageArrayInit(pages, regions, COUNT(regions));
    const struct BuddySetup buddySetup = {
        .pages = pages, .records = pageArrayRecords(regions, COUNT(regions)), .reach = reach, .badFree = buddyBadFree};
    buddyInit(&buddy, &buddySetup);
    buddyAdd(&buddy, RAM_BASE, RAM_BASE + RAM_SIZE);
    const uint8_t seed[RANDOM_SEED_SIZE] = {};
    randomSeed(&generator, seed);
    const struct SlabSetup slabSetup = {
        .buddy = &buddy,
        .reach = reach,
        .physicalOf = physicalOf,
        .badFree = recordBadFree,
        .corruptLink = recordCorruptLink,
        .random = generatorNow,
        .cores = cores,
    };
    slabInit(&slab, &slabSetup);
    badFrees = 0;
    corruptLinks = 0;
}

// 16 cores, as the dev PC's 16 threads.
static void start(void) {
    startFor(16);
}

static void *allocate(size_t size) {
    void *address = slabAllocate(&slab, size, GFP_KERNEL);
    REQUIRE(address != nullptr);
    return address;
}

// A class's slots in use, every core's counts summed.
static int64_t usedIn(const struct SlabCache *cache) {
    return slabSlotsUsed(&slab, (unsigned)(cache - slab.caches));
}

// The class a size lands in: the cache whose count of slots in use went up.
static uint32_t classFor(size_t size) {
    int64_t before[SLAB_CLASSES];
    for (unsigned index = 0; index < SLAB_CLASSES; index++) {
        before[index] = usedIn(&slab.caches[index]);
    }
    allocate(size);
    for (unsigned index = 0; index < SLAB_CLASSES; index++) {
        if (usedIn(&slab.caches[index]) != before[index]) {
            return slab.caches[index].size;
        }
    }
    return 0;
}

static struct SlabCache *cacheOf(uint32_t size) {
    for (unsigned index = 0; index < SLAB_CLASSES; index++) {
        if (slab.caches[index].size == size) {
            return &slab.caches[index];
        }
    }
    REQUIRE(!"no class of that size");
    return nullptr;
}

// A free slot's link as stored: Linux's freelist_ptr_encode, the next slot's address XORed with the cache's secret and
// the link's own address, byte-swapped.
static uint64_t encoded(const struct SlabCache *cache, const unsigned char *slot, const void *next) {
    uintptr_t link = (uintptr_t)(slot + cache->linkOffset);
    return (uintptr_t)next ^ cache->secret ^ __builtin_bswap64(link);
}

static uint64_t *rawLink(const struct SlabCache *cache, unsigned char *slot) {
    return (uint64_t *)(slot + cache->linkOffset);
}

// A class's first slab with free slots, and the slot it hands out next: slabs link their slots in a random order.
static struct Page *slabOf(uint32_t size) {
    return cacheOf(size)->partial;
}

static unsigned char *nextFree(uint32_t size) {
    return slabOf(size)->freeSlot;
}

// Where a free slot's link leads, decoded with the class's secret.
static unsigned char *decodedLink(const struct SlabCache *cache, unsigned char *slot) {
    return (unsigned char *)(*rawLink(cache, slot) ^ (encoded(cache, slot, nullptr)));
}

// Linux's kmalloc_index and its size_index table for 192 B and below.
TEST(aSizeGoesToTheSmallestClassHoldingIt) {
    start();
    const struct {
        size_t size;
        uint32_t class;
    } cases[] = {{1, 8},      {8, 8},       {9, 16},      {17, 32},     {24, 32},    {33, 64},   {64, 64},
                 {65, 96},    {96, 96},     {97, 128},    {129, 192},   {192, 192},  {193, 256}, {257, 512},
                 {513, 1024}, {1025, 2048}, {2049, 4096}, {4097, 8192}, {8192, 8192}};
    for (size_t index = 0; index < COUNT(cases); index++) {
        CHECK_EQUAL(classFor(cases[index].size), cases[index].class);
    }
}

// Linux's calculate_order for 16 cores: 24 slots or 8 pages, at most a sixteenth wasted. The three smallest classes
// lose a few slots to their bits at the slab's end; at most 64 slots keep their bits in the first record.
TEST(slabSizesFollowLinuxsRule) {
    start();
    const struct {
        uint32_t size;
        uint8_t order;
        uint32_t slots;
    } expected[] = {{8, 0, 496},  {16, 0, 252}, {32, 0, 127},  {64, 0, 64},   {96, 0, 42},  {128, 0, 32}, {192, 1, 42},
                    {256, 1, 32}, {512, 2, 32}, {1024, 3, 32}, {2048, 3, 16}, {4096, 3, 8}, {8192, 3, 4}};
    REQUIRE_EQUAL(COUNT(expected), (size_t)SLAB_CLASSES);
    for (unsigned index = 0; index < SLAB_CLASSES; index++) {
        CHECK_EQUAL(slab.caches[index].size, expected[index].size);
        CHECK_EQUAL(slab.caches[index].order, expected[index].order);
        CHECK_EQUAL(slab.caches[index].slots, expected[index].slots);
        CHECK_EQUAL(slab.caches[index].linkOffset, expected[index].size / 2 / 8 * 8);
    }
}

// Linux's second rule, at most a sixteenth of a slab wasted, holds for every class at any core count, so the slab
// leaves it out.
TEST(noClassWastesMoreThanASixteenth) {
    const unsigned coreCounts[] = {1, 2, 16, 64, 4096};
    for (size_t count = 0; count < COUNT(coreCounts); count++) {
        startFor(coreCounts[count]);
        for (unsigned index = 0; index < SLAB_CLASSES; index++) {
            uint64_t bytes = PAGE_SIZE << slab.caches[index].order;
            CHECK(bytes % slab.caches[index].size <= bytes / 16);
        }
    }
}

// One core asks for 4 × (fls(1) + 1) = 8 slots a slab.
TEST(fewerCoresMakeSmallerSlabs) {
    startFor(1);
    CHECK_EQUAL(cacheOf(1024)->order, 1u);
    CHECK_EQUAL(cacheOf(1024)->slots, 8u);
    CHECK_EQUAL(cacheOf(8192)->order, 3u);
}

static bool alignedTo(const void *address, uint64_t alignment) {
    return (uintptr_t)address % alignment == 0;
}

// Linux's promise: a power of two is aligned to itself; 96 and 192 land on multiples of 32 and 64.
TEST(slotsAreAlignedToTheirSize) {
    start();
    for (unsigned index = 0; index < SLAB_CLASSES; index++) {
        uint32_t size = slab.caches[index].size;
        uint64_t alignment = size == 96 ? 32 : size == 192 ? 64 : size;
        for (unsigned count = 0; count < 5; count++) {
            CHECK(alignedTo(allocate(size), alignment));
        }
    }
}

// A slab's every slot, and one more from a second slab: distinct, each holding what was written to it.
TEST(slotsHoldTheirBytesWithoutOverlapping) {
    start();
    static unsigned char *slots[65];
    for (unsigned index = 0; index < COUNT(slots); index++) {
        slots[index] = allocate(64);
        memset(slots[index], (int)index, 64);
    }
    CHECK_EQUAL(cacheOf(64)->slabs, 2u);
    for (unsigned index = 0; index < COUNT(slots); index++) {
        for (unsigned byte = 0; byte < 64; byte++) {
            REQUIRE_EQUAL(slots[index][byte], (unsigned char)index);
        }
        slabFree(&slab, slots[index]);
    }
    CHECK_EQUAL(badFrees, 0u);
    CHECK_EQUAL(cacheOf(64)->emptySlabCount, 2u);
}

TEST(aFreedSlotIsHandedOutNext) {
    start();
    allocate(32);
    void *address = allocate(32);
    slabFree(&slab, address);
    CHECK_EQUAL(allocate(32), address);
    CHECK_EQUAL(badFrees, 0u);
}

// A freed slot goes back on its slab's list, so a link to it is good: slots freed in any order come back.
TEST(freedSlotsComeBackThroughTheirLinks) {
    start();
    unsigned char *first = allocate(64);
    unsigned char *second = allocate(64);
    allocate(64);
    slabFree(&slab, first);
    slabFree(&slab, second);
    CHECK_EQUAL(allocate(64), second);
    CHECK_EQUAL(allocate(64), first);
    CHECK_EQUAL(corruptLinks, 0u);
}

// A full slab is off the list of slabs with room; a freed slot puts it back.
TEST(aFullSlabWithAFreedSlotIsUsedAgain) {
    start();
    static void *slots[65];
    for (unsigned index = 0; index < COUNT(slots); index++) {
        slots[index] = allocate(64);
    }
    slabFree(&slab, slots[10]);
    CHECK_EQUAL(allocate(64), slots[10]);
    CHECK_EQUAL(cacheOf(64)->slabs, 2u);
}

// An empty slab is kept for the next request, which takes no page from the buddy; draining gives it back.
TEST(anEmptySlabIsKeptUntilDrained) {
    start();
    uint64_t freeBefore = buddyFreePages(&buddy);
    void *first = allocate(1024);
    void *second = allocate(1024);
    CHECK_EQUAL(buddyFreePages(&buddy), freeBefore - 8);
    slabFree(&slab, first);
    slabFree(&slab, second);
    CHECK_EQUAL(cacheOf(1024)->slabs, 1u);
    CHECK_EQUAL(cacheOf(1024)->emptySlabCount, 1u);
    CHECK_EQUAL(slabPages(&slab), 8u);
    void *third = allocate(1024);
    CHECK_EQUAL(buddyFreePages(&buddy), freeBefore - 8);
    CHECK_EQUAL(cacheOf(1024)->emptySlabCount, 0u);
    slabFree(&slab, third);
    CHECK_EQUAL(slabDrain(&slab), 8u);
    CHECK_EQUAL(buddyFreePages(&buddy), freeBefore);
    CHECK_EQUAL(cacheOf(1024)->slabs, 0u);
}

// Linux's min_partial, max(5, min(10, log2(size) / 2)): 5 empty slabs a class, 6 for 4 and 8 KiB; past them, back
// to the buddy. Linux counts partly used slabs in it too, so a busy cache keeps none; ours counts only the empty.
TEST(eachClassKeepsLinuxsMinPartialOfEmptySlabs) {
    for (unsigned index = 0; index < SLAB_CLASSES; index++) {
        start();
        struct SlabCache *cache = &slab.caches[index];
        uint32_t kept = cache->size >= 4096 ? 6 : 5;
        CHECK_EQUAL(cache->keepEmpty, kept);
        uint64_t slots = (uint64_t)(kept + 3) * cache->slots;
        static void *handedOut[8 * 512];
        REQUIRE(slots <= COUNT(handedOut));
        for (uint64_t slot = 0; slot < slots; slot++) {
            handedOut[slot] = allocate(cache->size);
        }
        REQUIRE_EQUAL(cache->slabs, kept + 3);
        for (uint64_t slot = 0; slot < slots; slot++) {
            slabFree(&slab, handedOut[slot]);
        }
        CHECK_EQUAL(cache->slabs, kept);
        CHECK_EQUAL(cache->emptySlabCount, kept);
        CHECK_EQUAL(slabPages(&slab), (uint64_t)kept << cache->order);
        CHECK_EQUAL(slabDrain(&slab), (uint64_t)kept << cache->order);
        CHECK_EQUAL(slabPages(&slab), 0u);
    }
}

// A request fills a partly used slab before touching an empty one, so the empty stay whole to give back.
TEST(aPartlyUsedSlabServesBeforeAnEmptyOne) {
    start();
    struct SlabCache *cache = cacheOf(1024);
    static void *handedOut[2 * 64];
    REQUIRE(2 * cache->slots <= COUNT(handedOut));
    for (uint32_t slot = 0; slot < 2 * cache->slots; slot++) {
        handedOut[slot] = allocate(1024);
    }
    for (uint32_t slot = 0; slot < cache->slots; slot++) {
        slabFree(&slab, handedOut[slot]);
    }
    void *partly = handedOut[cache->slots + 3];
    slabFree(&slab, partly);
    REQUIRE_EQUAL(cache->emptySlabCount, 1u);
    CHECK_EQUAL(allocate(1024), partly);
    CHECK_EQUAL(cache->emptySlabCount, 1u);
}

// Past 8 KiB, a block of the buddy's, page-aligned, as Linux's kmalloc_large; up to 4 MiB.
TEST(bigSizesAreBlocksOfTheBuddys) {
    start();
    uint64_t freeBefore = buddyFreePages(&buddy);
    void *address = allocate(SLAB_LARGEST_CLASS + 1);
    CHECK(alignedTo(address, PAGE_SIZE));
    CHECK_EQUAL(buddyFreePages(&buddy), freeBefore - 4);
    CHECK_EQUAL(slabPages(&slab), 4u);
    slabFree(&slab, address);
    CHECK_EQUAL(buddyFreePages(&buddy), freeBefore);
    CHECK_EQUAL(slabPages(&slab), 0u);
    slabFree(&slab, allocate(KMALLOC_MAX_SIZE));
    CHECK_EQUAL(slabAllocate(&slab, KMALLOC_MAX_SIZE + 1, GFP_KERNEL), nullptr);
    CHECK_EQUAL(slabAllocate(&slab, SIZE_MAX, GFP_KERNEL), nullptr);
    CHECK_EQUAL(badFrees, 0u);
}

// Linux's kmalloc(0) is ZERO_SIZE_PTR; kfree takes it and nullptr.
TEST(zeroBytesIsZeroSizePtr) {
    start();
    CHECK_EQUAL(slabAllocate(&slab, 0, GFP_KERNEL), ZERO_SIZE_PTR);
    slabFree(&slab, ZERO_SIZE_PTR);
    slabFree(&slab, nullptr);
    CHECK_EQUAL(badFrees, 0u);
    CHECK_EQUAL(slabPages(&slab), 0u);
}

TEST(anUnknownFlagIsRefused) {
    start();
    CHECK_EQUAL(slabAllocate(&slab, 8, 1u << 7), nullptr);
    CHECK_EQUAL(slabAllocate(&slab, 8, BUDDY_LOW), nullptr);
    CHECK_EQUAL(slabPages(&slab), 0u);
}

TEST(runningOutIsNull) {
    start();
    uint64_t physical = 0;
    while (buddyAllocate(&buddy, 0, 0, &physical) == 0) {
    }
    CHECK_EQUAL(slabAllocate(&slab, 8, GFP_KERNEL), nullptr);
    CHECK_EQUAL(slabAllocate(&slab, SLAB_LARGEST_CLASS + 1, GFP_KERNEL), nullptr);
}

// A bad free is told why and frees nothing.
static void checkBadFree(const void *address, enum SlabBadFree why) {
    uint64_t pagesBefore = slabPages(&slab);
    unsigned badBefore = badFrees;
    slabFree(&slab, address);
    CHECK_EQUAL(badFrees, badBefore + 1);
    CHECK_EQUAL(lastBadFree, why);
    CHECK_EQUAL(slabPages(&slab), pagesBefore);
}

// Every double free, not only of the slot freed last (all Linux checks without debugging): one bit a slot.
TEST(everyDoubleFreeIsCaught) {
    start();
    const uint32_t sizes[] = {8, 64, 1024};
    for (size_t index = 0; index < COUNT(sizes); index++) {
        void *first = allocate(sizes[index]);
        void *second = allocate(sizes[index]);
        allocate(sizes[index]);
        slabFree(&slab, first);
        slabFree(&slab, second);
        int64_t usedBefore = usedIn(cacheOf(sizes[index]));
        checkBadFree(first, SLAB_ALREADY_FREE);
        checkBadFree(second, SLAB_ALREADY_FREE);
        CHECK_EQUAL(usedIn(cacheOf(sizes[index])), usedBefore);
    }
}

TEST(freeingInsideASlotIsCaught) {
    start();
    unsigned char *address = allocate(96);
    allocate(96);
    checkBadFree(address + 1, SLAB_NOT_A_SLOT);
    checkBadFree(address + 32, SLAB_NOT_A_SLOT);
    unsigned char *big = allocate(SLAB_LARGEST_CLASS + 1);
    checkBadFree(big + 8, SLAB_NOT_A_SLOT);
}

// The class-8 slab's last 64 bytes hold its bits: no slot is there.
TEST(freeingTheBitsAtASlabsEndIsCaught) {
    start();
    allocate(8);
    unsigned char *start = slabOf(8)->start;
    checkBadFree(start + 496 * 8, SLAB_NOT_A_SLOT);
    checkBadFree(start + PAGE_SIZE - 8, SLAB_NOT_A_SLOT);
}

// A slot on an 8-page slab's fifth page or past it is found from its first page's record, four pages back or more.
TEST(aSlotPastASlabsFirstPageIsFreed) {
    start();
    unsigned char *last = nullptr;
    for (unsigned index = 0; index < 17; index++) {
        unsigned char *slot = allocate(1024);
        last = slot > last ? slot : last;
    }
    REQUIRE(last >= slabOf(1024)->start + 4 * PAGE_SIZE);
    slabFree(&slab, last);
    CHECK_EQUAL(badFrees, 0u);
    CHECK_EQUAL(usedIn(cacheOf(1024)), 16u);
    checkBadFree(last + 4, SLAB_NOT_A_SLOT);
    checkBadFree(last, SLAB_ALREADY_FREE);
}

// The page after an order-0 slab is not the slab's, though the slab's record is the one two pages' alignment finds.
TEST(freeingAPageBesideASlabIsCaught) {
    start();
    allocate(8);
    uint64_t physical = 0;
    REQUIRE_EQUAL(buddyAllocate(&buddy, 0, 0, &physical), 0);
    unsigned char *beside = reach(nullptr, physical);
    REQUIRE_EQUAL(beside, slabOf(8)->start + PAGE_SIZE);
    checkBadFree(beside, SLAB_NOT_KMALLOC);
}

TEST(freeingMemoryNeverKmallocsIsCaught) {
    start();
    uint64_t physical = 0;
    REQUIRE_EQUAL(buddyAllocate(&buddy, 0, 0, &physical), 0);
    checkBadFree(reach(nullptr, physical), SLAB_NOT_KMALLOC);
    static unsigned char elsewhere[16];
    checkBadFree(elsewhere, SLAB_NOT_KMALLOC);
    unsigned char *big = allocate(SLAB_LARGEST_CLASS + 1);
    checkBadFree(big + PAGE_SIZE, SLAB_NOT_KMALLOC);
    slabFree(&slab, big);
    checkBadFree(big, SLAB_NOT_KMALLOC);
}

// A slab given back is no longer a slab: a free into it is caught.
TEST(freeingIntoASlabGivenBackIsCaught) {
    start();
    void *address = allocate(16);
    slabFree(&slab, address);
    slabDrain(&slab);
    checkBadFree(address, SLAB_NOT_KMALLOC);
}

TEST(theZeroFlagZeroesTheSlot) {
    start();
    allocate(64);
    unsigned char *address = allocate(64);
    memset(address, 0xaa, 64);
    slabFree(&slab, address);
    REQUIRE_EQUAL(slabAllocate(&slab, 64, __GFP_ZERO), address);
    for (unsigned byte = 0; byte < 64; byte++) {
        REQUIRE_EQUAL(address[byte], 0);
    }
}

TEST(withoutZeroingASlotKeepsItsBytes) {
    start();
    allocate(64);
    unsigned char *address = allocate(64);
    memset(address, 0xaa, 64);
    slabFree(&slab, address);
    REQUIRE_EQUAL(allocate(64), address);
    CHECK_EQUAL(address[0], 0xaa);
}

// Linux's init_on_alloc zeroes every slot, not only new slabs.
TEST(zeroingEverythingZeroesEverySlot) {
    start();
    slab.setup.zeroEverything = true;
    allocate(64);
    unsigned char *address = allocate(64);
    memset(address, 0xaa, 64);
    slabFree(&slab, address);
    REQUIRE_EQUAL(allocate(64), address);
    for (unsigned byte = 0; byte < 64; byte++) {
        REQUIRE_EQUAL(address[byte], 0);
    }
}

TEST(theBigSizesZeroToo) {
    start();
    unsigned char *dirty = allocate(3 * PAGE_SIZE);
    memset(dirty, 0xaa, 3 * PAGE_SIZE);
    slabFree(&slab, dirty);
    unsigned char *address = slabAllocate(&slab, 3 * PAGE_SIZE, __GFP_ZERO);
    REQUIRE_EQUAL(address, dirty);
    for (uint64_t byte = 0; byte < 3 * PAGE_SIZE; byte++) {
        REQUIRE_EQUAL(address[byte], 0);
    }
}

TEST(kmallocUsesTheSlabNamed) {
    start();
    kmallocUse(&slab);
    unsigned char *address = kmalloc(40, GFP_KERNEL);
    REQUIRE(address != nullptr);
    CHECK_EQUAL(usedIn(cacheOf(64)), 1u);
    void *kept = kmalloc(40, GFP_KERNEL);
    memset(address, 0xaa, 40);
    kfree(address);
    unsigned char *zeroed = kzalloc(40, GFP_KERNEL);
    REQUIRE_EQUAL(zeroed, address);
    for (unsigned byte = 0; byte < 40; byte++) {
        REQUIRE_EQUAL(zeroed[byte], 0);
    }
    kfree(zeroed);
    kfree(kept);
    CHECK_EQUAL(usedIn(cacheOf(64)), 0u);
    kmallocUse(nullptr);
    CHECK_EQUAL(kmalloc(8, GFP_KERNEL), nullptr);
}

TEST(slabBadFreesHaveNames) {
    CHECK_EQUAL(slabBadFreeName(SLAB_ALREADY_FREE), "already free");
    CHECK_EQUAL(slabBadFreeName(SLAB_NOT_A_SLOT), "not at a slot's start");
    CHECK_EQUAL(slabBadFreeName(SLAB_NOT_KMALLOC), "not kmalloc's");
    CHECK_EQUAL(slabBadFreeName((enum SlabBadFree)99), "unknown");
}

// Magazines for four cores, the running one in runningCore.
static struct SlabMagazines magazines[4];
static unsigned runningCore;

static unsigned coreNow(void *) {
    return runningCore;
}

// The kernel's call to the other cores, one by one on this thread: each empties its own as the running core. Cores
// in deaf do not answer, as a core whose call cannot come.
static unsigned drainCalls;
static bool deaf[COUNT(magazines)];

static void drainEachOther(void *) {
    drainCalls++;
    unsigned caller = runningCore;
    for (unsigned core = 0; core < COUNT(magazines); core++) {
        if (core != caller && !deaf[core]) {
            runningCore = core;
            slabDrainThisCore(&slab);
        }
    }
    runningCore = caller;
}

static void startWithMagazines(void) {
    start();
    memset(magazines, 0, sizeof(magazines));
    memset(deaf, 0, sizeof(deaf));
    runningCore = 0;
    drainCalls = 0;
    slab.setup.magazines = magazines;
    slab.setup.magazineCount = COUNT(magazines);
    slab.setup.core = coreNow;
    slab.setup.drainOthers = drainEachOther;
}

// A slot of 64 B taken and freed on core, which keeps it in its magazine.
static void fillMagazineOn(unsigned core) {
    unsigned caller = runningCore;
    runningCore = core;
    slabFree(&slab, allocate(64));
    runningCore = caller;
}

// Linux's calculate_sheaf_capacity: 60 slots below 256 B, 26 below 1 KiB, 12 below a page, else 4; rounded up so a
// magazine fills a class. Ours keep each slot's slab too, 16 bytes a slot, so the classes are 1024, 512, 256 and 96.
TEST(magazineSizesFollowLinuxsRule) {
    start();
    for (unsigned index = 0; index < SLAB_CLASSES; index++) {
        uint32_t size = slab.caches[index].size;
        uint32_t expected = size < 256 ? 63 : size < 1024 ? 31 : size < 4096 ? 15 : 5;
        CHECK_EQUAL(slab.caches[index].sheafCapacity, expected);
        uint64_t bytes = sizeof(struct SlabSheaf) + (uint64_t)expected * sizeof(struct SlabEntry);
        CHECK(bytes == 1024 || bytes == 512 || bytes == 256 || bytes == 96);
    }
}

// The first request fills a magazine from the slab, whose own slots come from the 1024 B class.
TEST(aRequestFillsTheCoresMagazine) {
    startWithMagazines();
    allocate(64);
    CHECK_EQUAL(slabCachedSlots(&slab), 62u);
    CHECK_EQUAL(usedIn(cacheOf(64)), 1u);
    CHECK_EQUAL(usedIn(cacheOf(1024)), 1u);
    CHECK_EQUAL(magazines[0].main[3]->count, 62u);
}

// Freed slots come back newest first, from the core's own magazine: no other core sees them.
TEST(eachCoreHasItsOwnMagazine) {
    startWithMagazines();
    void *first = allocate(64);
    void *second = allocate(64);
    slabFree(&slab, first);
    slabFree(&slab, second);
    runningCore = 1;
    void *elsewhere = allocate(64);
    CHECK(elsewhere != first && elsewhere != second);
    runningCore = 0;
    CHECK_EQUAL(allocate(64), second);
    CHECK_EQUAL(allocate(64), first);
    CHECK_EQUAL(badFrees, 0u);
}

// Frees on one core of what another took: main and spare fill, then full magazines go to the store, from which a
// third core takes without a new slab.
TEST(fullMagazinesMoveBetweenCoresThroughTheStore) {
    startWithMagazines();
    static void *slots[4 * 63];
    for (unsigned index = 0; index < COUNT(slots); index++) {
        slots[index] = allocate(64);
    }
    runningCore = 1;
    for (unsigned index = 0; index < COUNT(slots); index++) {
        slabFree(&slab, slots[index]);
    }
    CHECK_EQUAL(cacheOf(64)->fullCount, 2u);
    uint64_t slabsBefore = cacheOf(64)->slabs;
    runningCore = 2;
    for (unsigned index = 0; index < 63; index++) {
        allocate(64);
    }
    CHECK_EQUAL(cacheOf(64)->fullCount, 1u);
    CHECK_EQUAL(cacheOf(64)->slabs, slabsBefore);
    CHECK_EQUAL(badFrees, 0u);
}

// Past 10 full magazines in the store, a free gives a magazine's slots back to their slabs.
TEST(theStoreKeepsAtMostTenFullMagazines) {
    startWithMagazines();
    static void *slots[14 * 63];
    for (unsigned index = 0; index < COUNT(slots); index++) {
        slots[index] = allocate(64);
    }
    runningCore = 1;
    for (unsigned index = 0; index < COUNT(slots); index++) {
        slabFree(&slab, slots[index]);
    }
    CHECK_EQUAL(cacheOf(64)->fullCount, SLAB_STORE_FULL);
    CHECK(slabCachedSlots(&slab) <= (SLAB_STORE_FULL + 4) * 63);
    CHECK_EQUAL(usedIn(cacheOf(64)), 0u);
}

// A slot in a magazine has its bit clear, so freeing it again is caught, on any core.
TEST(aDoubleFreeIntoAMagazineIsCaught) {
    startWithMagazines();
    void *first = allocate(64);
    allocate(64);
    slabFree(&slab, first);
    checkBadFree(first, SLAB_ALREADY_FREE);
    runningCore = 3;
    checkBadFree(first, SLAB_ALREADY_FREE);
    CHECK_EQUAL(usedIn(cacheOf(64)), 1u);
}

// Draining gives every magazine's slots back, frees the magazines, and every slab with them.
TEST(drainingGivesEverySlabBack) {
    startWithMagazines();
    const uint32_t sizes[] = {8, 64, 192, 1024, 8192};
    static void *slots[100];
    for (unsigned core = 0; core < 3; core++) {
        runningCore = core;
        for (size_t size = 0; size < COUNT(sizes); size++) {
            for (unsigned index = 0; index < COUNT(slots); index++) {
                slots[index] = allocate(sizes[size]);
            }
            runningCore = (core + 1) % 3;
            for (unsigned index = 0; index < COUNT(slots); index++) {
                slabFree(&slab, slots[index]);
            }
            runningCore = core;
        }
    }
    // Full magazines from core 1 taken on core 2, which leaves its empty ones in the store; core 2's slots kept.
    static void *more[4 * 63];
    for (unsigned index = 0; index < COUNT(more); index++) {
        more[index] = allocate(64);
    }
    runningCore = 1;
    for (unsigned index = 0; index < COUNT(more); index++) {
        slabFree(&slab, more[index]);
    }
    runningCore = 2;
    for (unsigned index = 0; index < COUNT(more); index++) {
        more[index] = allocate(64);
    }
    CHECK(cacheOf(64)->emptyCount > 0);
    CHECK(slabCachedSlots(&slab) > 0);
    slabDrain(&slab);
    CHECK_EQUAL(slabCachedSlots(&slab), 0u);
    for (unsigned index = 0; index < SLAB_CLASSES; index++) {
        CHECK_EQUAL(slab.caches[index].fullCount, 0u);
        CHECK_EQUAL(slab.caches[index].emptyCount, 0u);
        CHECK_EQUAL(usedIn(&slab.caches[index]), slab.caches[index].size == 64 ? COUNT(more) : 0u);
    }
    for (unsigned index = 0; index < COUNT(more); index++) {
        slabFree(&slab, more[index]);
    }
    slabDrain(&slab);
    CHECK_EQUAL(slabPages(&slab), 0u);
    CHECK_EQUAL(badFrees, 0u);
    allocate(64);
}

// A drain asks the other cores once; each empties its own, and the slabs they emptied go back in the same drain.
TEST(aDrainAsksTheOtherCoresAndGivesBackTheSlabsTheyEmptied) {
    startWithMagazines();
    fillMagazineOn(2);
    CHECK(magazines[2].main[3] != nullptr);
    CHECK(slabDrain(&slab) > 0);
    CHECK_EQUAL(drainCalls, 1u);
    CHECK(magazines[2].main[3] == nullptr);
    CHECK_EQUAL(slabPages(&slab), 0u);
}

// No core's magazines are reached into from another: a core that does not answer keeps its own, whole.
TEST(aCoreThatDoesNotAnswerKeepsItsMagazines) {
    startWithMagazines();
    fillMagazineOn(0);
    fillMagazineOn(1);
    deaf[1] = true;
    struct SlabSheaf *kept = magazines[1].main[3];
    uint32_t count = kept->count;
    slabDrain(&slab);
    CHECK(magazines[0].main[3] == nullptr);
    CHECK(magazines[1].main[3] == kept);
    CHECK_EQUAL(kept->count, count);
    CHECK_EQUAL(slabCachedSlots(&slab), (uint64_t)count);
    CHECK_EQUAL(badFrees, 0u);
}

// A core's own drain empties its magazines only, with interrupts off while it does, and gives no slab back: that is
// the asking core's, once every core has answered.
static bool interruptsOnInDrain;

static bool physicalOfNotingInterrupts(void *context, const void *address, uint64_t *physical) {
    interruptsOnInDrain |= fakeInterruptsOn;
    return physicalOf(context, address, physical);
}

TEST(aCoreDrainsOnlyItsOwnMagazinesWithInterruptsOff) {
    startWithMagazines();
    fillMagazineOn(0);
    fillMagazineOn(3);
    uint64_t pages = slabPages(&slab);
    runningCore = 3;
    interruptsOnInDrain = false;
    slab.setup.physicalOf = physicalOfNotingInterrupts;
    slabDrainThisCore(&slab);
    slab.setup.physicalOf = physicalOf;
    CHECK(!interruptsOnInDrain);
    CHECK(fakeInterruptsOn);
    CHECK(magazines[3].main[3] == nullptr);
    CHECK(magazines[0].main[3] != nullptr);
    CHECK_EQUAL(slabPages(&slab), pages);
}

// Without anyone to ask (one core, or before the others start), a drain empties its own core's.
TEST(aDrainWithNobodyToAskEmptiesItsOwn) {
    startWithMagazines();
    slab.setup.drainOthers = nullptr;
    fillMagazineOn(0);
    slabDrain(&slab);
    CHECK_EQUAL(slabPages(&slab), 0u);
}

// With the buddy out of pages, a request drains the magazines, whose slabs go back, and tries once more.
TEST(runningOutDrainsTheMagazinesFirst) {
    startWithMagazines();
    void *slot = allocate(64);
    slabFree(&slab, slot);
    uint64_t physical = 0;
    while (buddyAllocate(&buddy, 0, BUDDY_NO_RECLAIM, &physical) == 0) {
    }
    CHECK(slabAllocate(&slab, 32, GFP_KERNEL) != nullptr);
    CHECK_EQUAL(badFrees, 0u);
}

// Every page of the buddy's, its last one included: BUDDY_NO_RECLAIM keeps the slab's.
static unsigned takeEveryPage(unsigned flags) {
    unsigned taken = 0;
    uint64_t physical = 0;
    while (buddyAllocate(&buddy, 0, flags, &physical) == 0) {
        taken++;
    }
    return taken;
}

// The slab, a reclaimer of the buddy's: with the buddy out of pages, a page request gets every page the slab held in
// magazines and kept empty slabs.
TEST(theBuddyRunningOutTakesTheSlabsPagesBack) {
    startWithMagazines();
    const uint32_t sizes[] = {8, 64, 1024, 8192};
    for (size_t size = 0; size < COUNT(sizes); size++) {
        slabFree(&slab, allocate(sizes[size]));
    }
    uint64_t held = slabPages(&slab);
    REQUIRE(held > 0);
    CHECK_EQUAL(takeEveryPage(BUDDY_NO_RECLAIM), RAM_SIZE / PAGE_SIZE - held);
    CHECK_EQUAL(takeEveryPage(0), held);
    CHECK_EQUAL(slabPages(&slab), 0u);
    CHECK_EQUAL(badFrees, 0u);
}

// The slab's own pages come without reclaiming: drained while filling a magazine, it would write into the freed
// magazine. Its request drains the slab once it holds nothing, and tries once more.
TEST(runningOutWhileFillingAMagazineIsSafe) {
    startWithMagazines();
    slabFree(&slab, allocate(64));
    takeEveryPage(BUDDY_NO_RECLAIM);
    void *slot = slabAllocate(&slab, 32, GFP_KERNEL);
    REQUIRE(slot != nullptr);
    slabFree(&slab, slot);
    slabDrain(&slab);
    CHECK_EQUAL(slabPages(&slab), 0u);
    CHECK_EQUAL(badFrees, 0u);
    CHECK_EQUAL(corruptLinks, 0u);
}

// With no page for a magazine, requests and frees go to the slabs straight.
TEST(withoutRoomForAMagazineTheSlabsServe) {
    startWithMagazines();
    uint64_t physical = 0;
    while (buddyAllocate(&buddy, 0, 0, &physical) == 0) {
    }
    buddyFree(&buddy, physical, 0);
    void *first = slabAllocate(&slab, 32, GFP_KERNEL);
    REQUIRE(first != nullptr);
    CHECK_EQUAL(slabCachedSlots(&slab), 0u);
    void *second = allocate(32);
    slabFree(&slab, second);
    CHECK_EQUAL(slabCachedSlots(&slab), 0u);
    checkBadFree(second, SLAB_ALREADY_FREE);
    slabFree(&slab, first);
    CHECK_EQUAL(cacheOf(32)->emptySlabCount, 1u);
    slabDrain(&slab);
    CHECK_EQUAL(slabPages(&slab), 0u);
}

// init_on_alloc zeroes a slot from a magazine too.
TEST(aSlotFromAMagazineIsZeroed) {
    startWithMagazines();
    slab.setup.zeroEverything = true;
    unsigned char *address = allocate(64);
    memset(address, 0xaa, 64);
    slabFree(&slab, address);
    REQUIRE_EQUAL(allocate(64), address);
    for (unsigned byte = 0; byte < 64; byte++) {
        REQUIRE_EQUAL(address[byte], 0);
    }
}

// Each class's secret is the generator's next number, in class order, so no two classes share one.
TEST(eachClassHasASecretFromTheGenerator) {
    start();
    struct Random expected;
    const uint8_t seed[RANDOM_SEED_SIZE] = {};
    randomSeed(&expected, seed);
    for (unsigned index = 0; index < SLAB_CLASSES; index++) {
        CHECK_EQUAL(slab.caches[index].secret, randomU64(&expected));
    }
    CHECK(slab.caches[0].secret != slab.caches[1].secret);
}

// A freed slot goes first on its slab's list, its link the old first slot, stored encoded. A second slot keeps the
// slab from going back to the buddy.
TEST(aFreeSlotsLinkIsStoredEncoded) {
    start();
    unsigned char *first = allocate(64);
    allocate(64);
    unsigned char *before = nextFree(64);
    slabFree(&slab, first);
    CHECK_EQUAL(nextFree(64), first);
    CHECK_EQUAL(*rawLink(cacheOf(64), first), encoded(cacheOf(64), first, before));
    CHECK(*rawLink(cacheOf(64), first) != (uintptr_t)before);
}

// An overflow from a slot writing a plain address over the next free slot's link: it decodes to no slot, so the slab
// is told, hands out the slot itself and drops the rest of the list; the next request takes a new slab.
TEST(aLinkOverwrittenByAnOverflowIsCaught) {
    start();
    allocate(64);
    unsigned char *second = nextFree(64);
    static unsigned char target[64];
    *rawLink(cacheOf(64), second) = (uintptr_t)target;
    CHECK_EQUAL(allocate(64), second);
    CHECK_EQUAL(corruptLinks, 1u);
    CHECK(allocate(64) != target);
    CHECK_EQUAL(cacheOf(64)->slabs, 2u);
    CHECK_EQUAL(badFrees, 0u);
}

// Even with the secret known, a link must land on a slot on its slab's free list: not a handed-out slot, not inside a
// free one, not one slot past the last (in the 8 B class, inside the bits at the slab's end, every free-list bit
// set), not outside the slab.
TEST(aForgedLinkToNoFreeSlotIsCaught) {
    static unsigned char outside[64];
    const uint32_t sizes[] = {64, 64, 8, 64};
    for (unsigned target = 0; target < 4; target++) {
        start();
        uint32_t size = sizes[target];
        struct SlabCache *cache = cacheOf(size);
        unsigned char *taken = allocate(size);
        unsigned char *next = nextFree(size);
        unsigned char *start = slabOf(size)->start;
        unsigned char *listed = decodedLink(cache, next);
        const unsigned char *targets[] = {taken, listed + 8, start + cache->slots * size, outside};
        *rawLink(cache, next) = encoded(cache, next, targets[target]);
        CHECK_EQUAL(allocate(size), next);
        CHECK_EQUAL(corruptLinks, 1u);
        allocate(size);
        CHECK_EQUAL(cache->slabs, 2u);
    }
}

// A slot in another core's magazine is free but off its slab's list: a link to it would hand it out twice.
TEST(aForgedLinkToASlotInAMagazineIsCaught) {
    startWithMagazines();
    struct SlabCache *cache = cacheOf(64);
    // The refill took 63 of the slab's 64 slots; one is left on its list.
    allocate(64);
    unsigned char *last = nextFree(64);
    unsigned char *inMagazine = magazines[0].main[3]->entries[0].slot;
    *rawLink(cache, last) = encoded(cache, last, inMagazine);
    runningCore = 1;
    allocate(64);
    CHECK_EQUAL(corruptLinks, 1u);
    for (unsigned index = 0; index < 62; index++) {
        CHECK(allocate(64) != inMagazine);
    }
}

// A slot's place in its one-page slab, from its address: a full slab is off the list slabOf reads.
static uint32_t indexOf(uint32_t size, const unsigned char *slot) {
    return (uint32_t)((uintptr_t)slot % PAGE_SIZE / size);
}

// Every slot of a new slab once, in no fixed order: all 64 of a 64 B slab, not in address order.
TEST(aNewSlabHandsOutEverySlotInARandomOrder) {
    start();
    unsigned char *slot = allocate(64);
    unsigned char *slabStart = slabOf(64)->start;
    bool seen[64] = {};
    unsigned inPlace = 0;
    for (unsigned count = 0; count < 64; count++) {
        if (count > 0) {
            slot = allocate(64);
        }
        REQUIRE(slot >= slabStart && slot < slabStart + PAGE_SIZE);
        uint32_t index = (uint32_t)((uint64_t)(slot - slabStart) / 64);
        CHECK(!seen[index]);
        seen[index] = true;
        inPlace += index == count;
    }
    CHECK_EQUAL(cacheOf(64)->slabs, 1u);
    CHECK(inPlace < 10);
}

// Each slab its own order, not one order a class rotated as Linux's: which slot follows which is shared by two
// rotations of one order nearly always, by two random orders about once in 63 pairs.
TEST(slabsGetOrdersOfTheirOwn) {
    start();
    uint32_t orders[2][64];
    for (unsigned slabNumber = 0; slabNumber < 2; slabNumber++) {
        for (unsigned count = 0; count < 64; count++) {
            orders[slabNumber][count] = indexOf(64, allocate(64));
        }
    }
    CHECK_EQUAL(cacheOf(64)->slabs, 2u);
    uint32_t follower[64] = {};
    for (unsigned count = 0; count + 1 < 64; count++) {
        follower[orders[0][count]] = orders[0][count + 1] + 1;
    }
    unsigned shared = 0;
    for (unsigned count = 0; count + 1 < 64; count++) {
        shared += follower[orders[1][count]] == orders[1][count + 1] + 1;
    }
    CHECK(shared < 6);
}

// All 24 orders of an 8 KiB slab's 4 slots come up about as often, 2400 fresh slabs (each drained, as a kept empty
// slab hands its slots out in the order they came back): 100 each, within 4 sigma.
TEST(everyOrderOfASlabsSlotsIsAsLikely) {
    start();
    unsigned counts[24] = {};
    for (unsigned round = 0; round < 2400; round++) {
        unsigned char *slots[4];
        unsigned left[4] = {0, 1, 2, 3};
        unsigned code = 0;
        unsigned factor = 6;
        for (unsigned place = 0; place < 4; place++) {
            slots[place] = allocate(8192);
        }
        // The slab's 4 slots: the lowest is its start.
        unsigned char *base = slots[0];
        for (unsigned place = 0; place < 4; place++) {
            base = slots[place] < base ? slots[place] : base;
        }
        for (unsigned place = 0; place < 3; place++) {
            unsigned index = (unsigned)((uint64_t)(slots[place] - base) / 8192);
            unsigned rank = 0;
            while (left[rank] != index) {
                rank++;
            }
            code += rank * factor;
            for (unsigned shift = rank; shift < 3 - place; shift++) {
                left[shift] = left[shift + 1];
            }
            factor /= 3 - place;
        }
        counts[code]++;
        for (unsigned place = 0; place < 4; place++) {
            slabFree(&slab, slots[place]);
        }
        slabDrain(&slab);
    }
    for (unsigned code = 0; code < 24; code++) {
        CHECK(counts[code] > 60 && counts[code] < 140);
    }
}

// The stress test's model: the blocks handed out, and which of the RAM's 8-byte pieces they hold (every block is
// aligned to 8 at least).
struct StressBlock {
    unsigned char *address;
    size_t size;
    uint64_t key;
};

static constexpr size_t STRESS_PIECE = 8;
static constexpr unsigned STRESS_MOST_BLOCKS = 4096;
static struct StressBlock stressBlocks[STRESS_MOST_BLOCKS];
static unsigned stressBlockCount;
static bool stressPieceHeld[RAM_SIZE / STRESS_PIECE];

// Whether any of the block's pieces is held, after setting each to held.
static bool stressHold(const unsigned char *address, size_t size, bool held) {
    bool anyWas = false;
    size_t first = (size_t)(address - ram) / STRESS_PIECE;
    for (size_t piece = first; piece < first + (size + STRESS_PIECE - 1) / STRESS_PIECE; piece++) {
        anyWas |= stressPieceHeld[piece];
        stressPieceHeld[piece] = held;
    }
    return anyWas;
}

// The alignment slabAllocate promises a size: the class's when a power of two (32 for 96, 64 for 192), a page past
// the classes.
static size_t stressAlignment(size_t size) {
    if (size > SLAB_LARGEST_CLASS) {
        return PAGE_SIZE;
    }
    // The smallest class that fits, read plainly: the model of the slab's faster table.
    uint32_t class = 0;
    for (unsigned index = 0; index < SLAB_CLASSES && class == 0; index++) {
        class = slab.caches[index].size >= size ? slab.caches[index].size : 0;
    }
    return class == 96 ? 32 : class == 192 ? 64 : class;
}

// 1 B to 64 KiB, as many of each power of two as of any other, so the small classes and the buddy's blocks are both
// asked for often.
static size_t stressSize(struct Random *random) {
    return 1 + randomBelow(random, 1u << (1 + randomBelow(random, 16)));
}

static void stressAllocate(struct Random *random) {
    size_t size = stressSize(random);
    gfp_t flags = randomBelow(random, 4) == 0 ? __GFP_ZERO : GFP_KERNEL;
    unsigned char *address = slabAllocate(&slab, size, flags);
    REQUIRE(address != nullptr);
    REQUIRE(address >= ram && address + size <= ram + RAM_SIZE);
    REQUIRE_EQUAL((uintptr_t)(address - ram) % stressAlignment(size), 0u);
    REQUIRE(!stressHold(address, size, true));
    if ((flags & __GFP_ZERO) != 0) {
        REQUIRE_EQUAL(patternCheckZero(address, size), PATTERN_INTACT);
    }
    uint64_t key = randomU64(random);
    patternFill(address, size, (uint64_t)(uintptr_t)address, key);
    REQUIRE(stressBlockCount < STRESS_MOST_BLOCKS);
    stressBlocks[stressBlockCount++] = (struct StressBlock){.address = address, .size = size, .key = key};
}

static void stressFree(unsigned index) {
    struct StressBlock block = stressBlocks[index];
    REQUIRE_EQUAL(patternCheck(block.address, block.size, (uint64_t)(uintptr_t)block.address, block.key),
                  PATTERN_INTACT);
    slabFree(&slab, block.address);
    stressHold(block.address, block.size, false);
    stressBlocks[index] = stressBlocks[--stressBlockCount];
}

// 100,000 random requests and frees on four cores with magazines, a block often freed on another core than the one
// that asked, against a model of the bytes handed out: each block inside the RAM, aligned as promised, holding no
// byte already out, zeroed when asked, its pattern intact when freed (no link or magazine written into it); every
// page either the buddy's or the slab's; after everything is freed and drained, every page the buddy's again.
TEST(randomKmallocsAndFreesMatchAModel) {
    startWithMagazines();
    memset(stressPieceHeld, 0, sizeof(stressPieceHeld));
    stressBlockCount = 0;
    struct Random random;
    const uint8_t seed[RANDOM_SEED_SIZE] = {13};
    randomSeed(&random, seed);
    for (unsigned step = 0; step < STRESS_STEPS; step++) {
        runningCore = randomBelow(&random, COUNT(magazines));
        if (stressBlockCount == 0 || randomBelow(&random, 2) == 0) {
            stressAllocate(&random);
        } else {
            stressFree(randomBelow(&random, stressBlockCount));
        }
        REQUIRE_EQUAL(buddyFreePages(&buddy) + slabPages(&slab), RAM_SIZE / PAGE_SIZE);
        REQUIRE_EQUAL(badFrees, 0u);
        REQUIRE_EQUAL(corruptLinks, 0u);
    }
    while (stressBlockCount > 0) {
        stressFree(stressBlockCount - 1);
    }
    slabDrain(&slab);
    CHECK_EQUAL(slabPages(&slab), 0u);
    CHECK_EQUAL(buddyFreePages(&buddy), RAM_SIZE / PAGE_SIZE);
}
