#include "lib/format.h"
#include "mm/memory_stats.h"
#include "test.h"

#include <string.h>

static constexpr uint64_t MIB = 1024 * 1024;
static constexpr uint64_t GIB = 1024 * MIB;

// The per-page array for RAM up to 4 GiB + 8 MiB, in a buffer.
static constexpr uint64_t ARRAY_PAGES = (4 * GIB + 8 * MIB) / PAGE_SIZE;
static struct Page pages[ARRAY_PAGES];
static struct Buddy buddy;
static char text[256];
static char expected[256];

static void badFree(void *, uint64_t, unsigned, enum BuddyBadFree) {
    REQUIRE(!"a bad free");
}

// 4 MiB below 4 GiB and 8 MiB above, handed to the buddy.
static void start(void) {
    const struct BootMemoryRegion regions[] = {
        {.base = 4 * MIB, .length = 4 * MIB, .type = BOOT_MEMORY_USABLE},
        {.base = 4 * GIB, .length = 8 * MIB, .type = BOOT_MEMORY_USABLE},
    };
    memset(pages, 0, sizeof(pages));
    pageArrayInit(pages, regions, 2);
    const struct BuddySetup setup = {.pages = pages, .records = pageArrayRecords(regions, 2), .badFree = badFree};
    buddyInit(&buddy, &setup);
    buddyAdd(&buddy, 4 * MIB, 8 * MIB);
    buddyAdd(&buddy, 4 * GIB, 4 * GIB + 8 * MIB);
}

// Orders 0-9 once each and order 10 once, as a 4 MiB block split for one page leaves them.
static const char ALL_ONES[] = "     1      1      1      1      1      1      1      1      1      1      1 ";
static const char ONLY_TOP[] = "     0      0      0      0      0      0      0      0      0      0      1 ";

// Linux's frag_show_print: the zone's name in 8 columns, each order's count in 6, a space after each.
TEST(buddyInfoIsLinuxsLine) {
    start();
    uint64_t physical = 0;
    REQUIRE_EQUAL(buddyAllocate(&buddy, 0, 0, &physical), 0);
    memoryStatsBuddyInfo(&buddy, BUDDY_POOL_HIGH, text, sizeof(text));
    formatText(expected, sizeof(expected), "Node 0, zone   Normal %s", ALL_ONES);
    CHECK_EQUAL(text, expected);
    memoryStatsBuddyInfo(&buddy, BUDDY_POOL_LOW, text, sizeof(text));
    formatText(expected, sizeof(expected), "Node 0, zone    DMA32 %s", ONLY_TOP);
    CHECK_EQUAL(text, expected);
}

// Linux's mem_init_print_info: free and all RAM, the image's parts in KiB rounded down, reserved = RAM - managed.
TEST(theBootLineIsLinuxs) {
    start();
    uint64_t physical = 0;
    REQUIRE_EQUAL(buddyAllocate(&buddy, 2, 0, &physical), 0);
    const struct MemoryImageSizes image = {
        .code = 1500 * 1024 + 1023,
        .rwdata = 64 * 1024,
        .rodata = 300 * 1024,
        .init = 0,
        .bss = 4100 * 1024,
    };
    memoryStatsBootLine(&buddy, 5 * PAGE_BLOCK_PAGES, &image, text, sizeof(text));
    formatText(expected, sizeof(expected), "Memory: 12272K/20480K available (%s, %s)",
               "1500K kernel code, 64K rwdata, 300K rodata, 0K init, 4100K bss", "8192K reserved, 0K cma-reserved");
    CHECK_EQUAL(text, expected);
}

// A cut text still ends in '\0'; the length the whole needs comes back.
TEST(aShortBufferIsCut) {
    start();
    char small[16];
    size_t length = memoryStatsBuddyInfo(&buddy, BUDDY_POOL_LOW, small, sizeof(small));
    CHECK_EQUAL(length, strlen("Node 0, zone    DMA32 ") + strlen(ONLY_TOP));
    CHECK_EQUAL(small, "Node 0, zone   ");
}
