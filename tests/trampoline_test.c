#include "arch/paging.h"
#include "lib/errno.h"
#include "page_table_helpers.h"
#include "smp/trampoline.h"
#include "test.h"

#define COUNT(array) (sizeof(array) / sizeof((array)[0]))

static constexpr uint64_t MIB = 1024 * 1024;

// Linux's memblock hands out from the top down, so its trampoline sits as high below 1 MiB as memory allows.
TEST(theHighestTwoUsablePagesBelow1MiBAreTaken) {
    const struct BootMemoryRegion regions[] = {
        {.base = 0x1000, .length = 0x9e000, .type = BOOT_MEMORY_USABLE},
        {.base = 0x9f000, .length = 0x61000, .type = BOOT_MEMORY_RESERVED},
        {.base = 0x100000, .length = 0x1000000, .type = BOOT_MEMORY_USABLE},
    };
    struct TrampolinePages pages = {};
    REQUIRE_EQUAL(trampolinePickPages(regions, COUNT(regions), &pages), 0);
    CHECK_EQUAL(pages.code, 0x9d000ull);
    CHECK_EQUAL(pages.data, 0x9e000ull);
    CHECK_EQUAL(trampolineVector(&pages), 0x9du);
}

// A region running past 1 MiB counts only below it: the SIPI's vector names a page below 1 MiB.
TEST(aRegionPast1MiBIsCutThere) {
    const struct BootMemoryRegion regions[] = {
        {.base = 0x80000, .length = 2 * MIB, .type = BOOT_MEMORY_USABLE},
    };
    struct TrampolinePages pages = {};
    REQUIRE_EQUAL(trampolinePickPages(regions, COUNT(regions), &pages), 0);
    CHECK_EQUAL(pages.code, 0xfe000ull);
    CHECK_EQUAL(pages.data, 0xff000ull);
}

// Only usable memory: the loader's own still holds it, the rest is firmware's or a device's.
TEST(onlyUsableMemoryIsTaken) {
    const struct BootMemoryRegion regions[] = {
        {.base = 0x10000, .length = 0x2000, .type = BOOT_MEMORY_USABLE},
        {.base = 0x20000, .length = 0x10000, .type = BOOT_MEMORY_LOADER_RECLAIMABLE},
        {.base = 0x30000, .length = 0x10000, .type = BOOT_MEMORY_ACPI_NVS},
        {.base = 0x40000, .length = 0x10000, .type = BOOT_MEMORY_RESERVED},
    };
    struct TrampolinePages pages = {};
    REQUIRE_EQUAL(trampolinePickPages(regions, COUNT(regions), &pages), 0);
    CHECK_EQUAL(pages.code, 0x10000ull);
    CHECK_EQUAL(pages.data, 0x11000ull);
}

// A region's ragged edges are cut inward to whole pages.
TEST(aRegionIsCutToWholePages) {
    const struct BootMemoryRegion regions[] = {
        {.base = 0x10800, .length = 0x2800, .type = BOOT_MEMORY_USABLE},
        {.base = 0x50000, .length = 0x2fff, .type = BOOT_MEMORY_USABLE},
    };
    struct TrampolinePages pages = {};
    REQUIRE_EQUAL(trampolinePickPages(regions, COUNT(regions), &pages), 0);
    CHECK_EQUAL(pages.code, 0x50000ull);
    CHECK_EQUAL(pages.data, 0x51000ull);
}

// Page 0 holds real mode's interrupt table and the BIOS's data; Limine starts its search at 0x1000 too.
TEST(pageZeroIsNeverTaken) {
    const struct BootMemoryRegion short_[] = {
        {.base = 0, .length = 0x2000, .type = BOOT_MEMORY_USABLE},
    };
    struct TrampolinePages pages = {};
    CHECK_EQUAL(trampolinePickPages(short_, COUNT(short_), &pages), -ENOMEM);
    const struct BootMemoryRegion enough[] = {
        {.base = 0, .length = 0x3000, .type = BOOT_MEMORY_USABLE},
    };
    REQUIRE_EQUAL(trampolinePickPages(enough, COUNT(enough), &pages), 0);
    CHECK_EQUAL(pages.code, 0x1000ull);
    CHECK_EQUAL(pages.data, 0x2000ull);
}

// One page alone is too little, and two in different regions are not taken apart: the data page is the code's next.
TEST(withoutTwoTouchingPagesThereIsNone) {
    const struct BootMemoryRegion regions[] = {
        {.base = 0x10000, .length = 0x1000, .type = BOOT_MEMORY_USABLE},
        {.base = 0x12000, .length = 0x1000, .type = BOOT_MEMORY_USABLE},
        {.base = 0x100000, .length = MIB, .type = BOOT_MEMORY_USABLE},
    };
    struct TrampolinePages pages = {};
    CHECK_EQUAL(trampolinePickPages(regions, COUNT(regions), &pages), -ENOMEM);
    CHECK_EQUAL(trampolinePickPages(regions, 0, &pages), -ENOMEM);
}

// Static: 512 KiB.
static struct FakePhysical fake;
static struct PageTableMemory memory;
static const struct TrampolinePages LOW_PAGES = {.code = 0x9d000, .data = 0x9e000};

// Tables below 4 GiB, as the climb's 32-bit CR3 needs.
static void startLowMemory(void) {
    fakePhysicalInit(&fake, FAKE_PHYSICAL_PAGES);
    fake.base = 0x10000000;
    memory = fakePhysicalMemory(&fake);
}

static int translate(uint64_t root, uint64_t virtual, struct PageTranslation *translation) {
    *translation = (struct PageTranslation){};
    return pageTableTranslate(&memory, root, virtual, translation);
}

// The code at its own address, readable and executable, never writable; the data readable alone.
TEST(theTableMapsTheTwoPagesOneToOne) {
    startLowMemory();
    uint64_t root = 0;
    REQUIRE_EQUAL(trampolineBuildTable(&memory, &LOW_PAGES, &root), 0);
    CHECK(root < 0x100000000);
    struct PageTranslation code = {};
    REQUIRE_EQUAL(translate(root, LOW_PAGES.code, &code), 0);
    CHECK_EQUAL(code.physical, LOW_PAGES.code);
    CHECK_EQUAL(code.pageSize, PAGE_SIZE);
    CHECK_EQUAL(code.flags & (PAGE_WRITE | PAGE_NO_EXECUTE | PAGE_USER | PAGE_GLOBAL), 0ull);
    struct PageTranslation data = {};
    REQUIRE_EQUAL(translate(root, LOW_PAGES.data, &data), 0);
    CHECK_EQUAL(data.physical, LOW_PAGES.data);
    CHECK_EQUAL(data.flags & (PAGE_WRITE | PAGE_NO_EXECUTE | PAGE_USER | PAGE_GLOBAL), PAGE_NO_EXECUTE);
}

// Nothing else in the low half: not low memory around the pages, not page 0.
TEST(theTableMapsNothingElse) {
    startLowMemory();
    uint64_t root = 0;
    REQUIRE_EQUAL(trampolineBuildTable(&memory, &LOW_PAGES, &root), 0);
    struct PageTranslation translation = {};
    CHECK_EQUAL(translate(root, 0, &translation), -EFAULT);
    CHECK_EQUAL(translate(root, LOW_PAGES.code - PAGE_SIZE, &translation), -EFAULT);
    CHECK_EQUAL(translate(root, LOW_PAGES.data + PAGE_SIZE, &translation), -EFAULT);
    for (size_t index = 1; index < PAGE_TABLE_ENTRIES; index++) {
        CHECK_EQUAL(fakeEntry(&fake, root, index), 0ull);
    }
}

// A 32-bit CR3 cannot name a table above 4 GiB.
TEST(aTopTableAbove4GiBIsRefused) {
    fakePhysicalInit(&fake, FAKE_PHYSICAL_PAGES);
    memory = fakePhysicalMemory(&fake);
    uint64_t root = 0;
    CHECK_EQUAL(trampolineBuildTable(&memory, &LOW_PAGES, &root), -ERANGE);
}

TEST(aTableWithoutMemoryFails) {
    startLowMemory();
    fake.most = 2;
    uint64_t root = 0;
    CHECK_EQUAL(trampolineBuildTable(&memory, &LOW_PAGES, &root), -ENOMEM);
}

// The kernel's half, so the climb's jump into the kernel lands; the low half's 1:1 map kept.
TEST(theKernelHalfIsCopiedIn) {
    startLowMemory();
    uint64_t root = 0;
    REQUIRE_EQUAL(trampolineBuildTable(&memory, &LOW_PAGES, &root), 0);
    uint64_t kernelRoot = 0;
    REQUIRE_EQUAL(pageTableCreate(&memory, &kernelRoot), 0);
    uint64_t *kernelEntries = memory.reach(memory.context, kernelRoot);
    kernelEntries[0] = 0x5003;
    kernelEntries[255] = 0x6003;
    kernelEntries[256] = 0x7003;
    kernelEntries[511] = 0x8003;
    uint64_t lowEntry = fakeEntry(&fake, root, 0);
    trampolineCopyKernelHalf(&memory, root, kernelRoot);
    CHECK_EQUAL(fakeEntry(&fake, root, 0), lowEntry);
    CHECK_EQUAL(fakeEntry(&fake, root, 255), 0ull);
    CHECK_EQUAL(fakeEntry(&fake, root, 256), 0x7003ull);
    CHECK_EQUAL(fakeEntry(&fake, root, 511), 0x8003ull);
}
