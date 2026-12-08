#include "address_space_helpers.h"
#include "arch/apic.h"
#include "arch/paging.h"
#include "lib/errno.h"
#include "log/log.h"
#include "log_helpers.h"
#include "mm/entry_area.h"
#include "mm/layout.h"
#include "mm/page_table.h"
#include "mm/pti.h"
#include "page_table_helpers.h"
#include "test.h"

#include <string.h>

// Page-table isolation: which CPUs need it (Linux v6.12's cpu_vuln_whitelist), the pair of top-level tables, and the
// doorway, the pages of the kernel a program's own table holds.

static bool hasMeltdown(enum CpuVendor vendor, unsigned family, unsigned model, uint64_t capabilities) {
    const struct PtiCpu cpu = {.vendor = vendor, .family = family, .model = model, .archCapabilities = capabilities};
    return ptiCpuHasMeltdown(&cpu);
}

TEST(meltdownIsEveryCpuButLinuxsList) {
    // Kaby Lake; an unknown vendor's; Silvermont, an Atom that speculates.
    CHECK(hasMeltdown(CPU_VENDOR_INTEL, 6, 0x8e, 0));
    CHECK(hasMeltdown(CPU_VENDOR_OTHER, 6, 0x1c, 0));
    CHECK(hasMeltdown(CPU_VENDOR_INTEL, 6, 0x37, 0));
    // Zen 4, K8, Hygon.
    CHECK(!hasMeltdown(CPU_VENDOR_AMD, 0x19, 0x61, 0));
    CHECK(!hasMeltdown(CPU_VENDOR_AMD, 0x0f, 0x41, 0));
    CHECK(!hasMeltdown(CPU_VENDOR_HYGON, 0x18, 0, 0));
    const unsigned atoms[] = {0x1c, 0x26, 0x27, 0x35, 0x36};
    for (size_t index = 0; index < sizeof(atoms) / sizeof(atoms[0]); index++) {
        CHECK(!hasMeltdown(CPU_VENDOR_INTEL, 6, atoms[index], 0));
    }
    // The same model number in another family is another CPU.
    CHECK(hasMeltdown(CPU_VENDOR_INTEL, 15, 0x1c, 0));
    // Ice Lake on, saying so itself; any other bit says nothing of it.
    CHECK(!hasMeltdown(CPU_VENDOR_INTEL, 6, 0x7e, ARCH_CAPABILITIES_RDCL_NO));
    CHECK(hasMeltdown(CPU_VENDOR_INTEL, 6, 0x8e, ~ARCH_CAPABILITIES_RDCL_NO));
}

static void ignore(void *, const char *, va_list) {}

// Whether a CPU is isolated after line; logged is the line of Linux's that must come with it, nullptr for none.
static bool wantedAfter(const char *line, enum CpuVendor vendor, const char *logged) {
    const struct SettingsReport quiet = {.error = ignore, .notice = ignore};
    struct SettingsUnknown unknown;
    settingsApply(line, &ptiSettings, 1, &quiet, &unknown);
    static struct Collected collected;
    static struct LogConsole console;
    collectFromNow(&kernelLog, &console, &collected);
    const struct PtiCpu cpu = {.vendor = vendor, .family = 6, .model = 0x8e};
    bool wanted = ptiWanted(&kernelLog, &cpu);
    logRemoveConsole(&kernelLog, &console);
    if (logged == nullptr) {
        CHECK_EQUAL(collected.length, (size_t)0);
    } else {
        CHECK(strstr(collected.text, logged) != nullptr);
    }
    return wanted;
}

TEST(ptiFollowsLinuxsSettings) {
    const char *forced = "Kernel/User page tables isolation: force enabled on command line.";
    const char *disabled = "Kernel/User page tables isolation: disabled on command line.";
    CHECK(wantedAfter("", CPU_VENDOR_INTEL, nullptr));
    CHECK(!wantedAfter("", CPU_VENDOR_AMD, nullptr));
    CHECK(wantedAfter("pti=on", CPU_VENDOR_INTEL, nullptr));
    CHECK(wantedAfter("pti=on", CPU_VENDOR_AMD, forced));
    CHECK(!wantedAfter("pti=off", CPU_VENDOR_INTEL, disabled));
    CHECK(!wantedAfter("pti=off", CPU_VENDOR_AMD, nullptr));
    CHECK(wantedAfter("pti=auto", CPU_VENDOR_INTEL, nullptr));
    CHECK(!wantedAfter("nopti", CPU_VENDOR_INTEL, disabled));
    CHECK(wantedAfter("nopti pti=auto", CPU_VENDOR_INTEL, nullptr));
}

static constexpr uint64_t USER_PAGE = 0x400000;
static constexpr uint64_t TOP_SLOT = 1ull << 39;
static constexpr uint64_t PHYSICAL = 0x80000000;

static struct FakePhysical fake;
static struct PageTableMemory memory;

static uint64_t kernelHalfMapped(uint64_t root) {
    return pageTableMapped(&memory, root, LAYOUT_SPACE_START, USER_HALF_END);
}

static uint64_t startPair(void) {
    fakePhysicalInit(&fake, FAKE_PHYSICAL_PAGES);
    memory = fakePhysicalPairs(&fake);
    uint64_t root = 0;
    REQUIRE_EQUAL(pageTableCreate(&memory, &root), 0);
    return root;
}

static uint64_t startSingle(void) {
    fakePhysicalInit(&fake, FAKE_PHYSICAL_PAGES);
    memory = fakePhysicalMemory(&fake);
    uint64_t root = 0;
    REQUIRE_EQUAL(pageTableCreate(&memory, &root), 0);
    return root;
}

static void mapUser(uint64_t root, uint64_t virtual) {
    REQUIRE_EQUAL(pageTableMap(&memory, root, virtual, PHYSICAL, PAGE_SIZE, PAGE_USER, PAGE_SIZE), 0);
}

// Entry index of the pair: the same table in both, for running code only in the user's.
static void checkPaired(uint64_t root, size_t index) {
    uint64_t user = fakeEntry(&fake, root + PAGE_SIZE, index);
    CHECK(user != 0);
    CHECK_EQUAL(user & PAGE_NO_EXECUTE, (uint64_t)0);
    CHECK_EQUAL(fakeEntry(&fake, root, index), user | PAGE_NO_EXECUTE);
}

TEST(aPairSharesEveryUserTable) {
    uint64_t root = startPair();
    mapUser(root, USER_PAGE);
    // The pair and three tables below it, not six.
    CHECK_EQUAL(fakePhysicalHeld(&fake), (size_t)5);
    checkPaired(root, 0);
    // Below the top both share one entry, so it must leave running code to the page's own.
    uint64_t below = fakeEntry(&fake, root, 0) & PAGE_ADDRESS_MASK;
    CHECK_EQUAL(fakeEntry(&fake, below, 0) & PAGE_NO_EXECUTE, (uint64_t)0);
    // A page mapped later in the same slot needs nothing more; one in the next slot is kept in both.
    mapUser(root, USER_PAGE + PAGE_SIZE);
    mapUser(root, TOP_SLOT);
    CHECK_EQUAL(pageTableMapped(&memory, root + PAGE_SIZE, 0, USER_HALF_END), 3 * PAGE_SIZE);
}

TEST(aPairsKernelHalfIsNotMirrored) {
    uint64_t root = startPair();
    REQUIRE_EQUAL(pageTableMap(&memory, root, ENTRY_AREA_START, PHYSICAL, PAGE_SIZE, 0, PAGE_SIZE), 0);
    CHECK_EQUAL(fakeEntry(&fake, root + PAGE_SIZE, 510), (uint64_t)0);
    CHECK_EQUAL(fakeEntry(&fake, root, 510) & PAGE_NO_EXECUTE, (uint64_t)0);
}

// The kernel's tables with isolation: PAGE_GLOBAL asked for and left out, the other rights kept.
TEST(droppedBitsAreLeftOutOfEveryPage) {
    uint64_t root = startSingle();
    memory.dropped = PAGE_GLOBAL;
    const uint64_t flags = PAGE_GLOBAL | PAGE_NO_EXECUTE;
    REQUIRE_EQUAL(pageTableMap(&memory, root, 0, PHYSICAL, PAGE_SIZE, flags, PAGE_SIZE), 0);
    REQUIRE_EQUAL(pageTableMapRepeated(&memory, root, TOP_SLOT, PAGE_SIZE, PHYSICAL, flags), 0);
    const uint64_t pages[] = {0, TOP_SLOT};
    for (size_t index = 0; index < 2; index++) {
        struct PageTranslation translation = {};
        REQUIRE_EQUAL(pageTableTranslate(&memory, root, pages[index], &translation), 0);
        CHECK_EQUAL(translation.flags & flags, PAGE_NO_EXECUTE);
    }
}

// The core that hooked the table has not stored the user's entry yet: whoever walks past does.
TEST(aWalkFillsAMissingUserEntry) {
    uint64_t root = startPair();
    mapUser(root, USER_PAGE);
    ((uint64_t *)memory.reach(memory.context, root + PAGE_SIZE))[0] = 0;
    mapUser(root, USER_PAGE + PAGE_SIZE);
    checkPaired(root, 0);
}

static void ignorePage(void *, uint64_t, uint64_t, uint64_t) {}

static void ignoreTable(void *, uint64_t, uint64_t) {}

static void releaseFirstSlot(uint64_t root) {
    const struct PageRelease release = {.page = ignorePage, .table = ignoreTable};
    REQUIRE_EQUAL(pageTableRelease(&memory, root, USER_PAGE, USER_PAGE + PAGE_SIZE, 0, TOP_SLOT, &release), 0);
}

// A table handed over must be out of both tables, or a program would reach it once it is freed.
TEST(aReleaseClearsBothTables) {
    uint64_t root = startPair();
    mapUser(root, USER_PAGE);
    mapUser(root, TOP_SLOT);
    releaseFirstSlot(root);
    CHECK_EQUAL(fakeEntry(&fake, root, 0), (uint64_t)0);
    CHECK_EQUAL(fakeEntry(&fake, root + PAGE_SIZE, 0), (uint64_t)0);
    checkPaired(root, 1);
}

// Without isolation a top-level table is one page, and the page after it is someone else's.
TEST(aSingleTableLeavesTheNextPageAlone) {
    uint64_t root = startSingle();
    uint64_t next = 0;
    REQUIRE_EQUAL(memory.allocate(memory.context, &next), 0);
    REQUIRE_EQUAL(next, root + PAGE_SIZE);
    uint64_t *words = memory.reach(memory.context, next);
    mapUser(root, USER_PAGE);
    CHECK_EQUAL(words[0], (uint64_t)0);
    words[0] = 7;
    releaseFirstSlot(root);
    CHECK_EQUAL(words[0], (uint64_t)7);
}

TEST(mappedBytesCountPagesOfEverySize) {
    uint64_t root = startSingle();
    CHECK_EQUAL(pageTableMapped(&memory, root, 0, USER_HALF_END), (uint64_t)0);
    uint64_t size = PAGE_SIZE_2M + PAGE_SIZE;
    REQUIRE_EQUAL(pageTableMap(&memory, root, PAGE_SIZE_2M, PHYSICAL, size, 0, PAGE_SIZE_2M), 0);
    CHECK_EQUAL(pageTableMapped(&memory, root, 0, USER_HALF_END), size);
    // A range cutting the huge page counts its part.
    CHECK_EQUAL(pageTableMapped(&memory, root, PAGE_SIZE, PAGE_SIZE_2M), PAGE_SIZE);
    CHECK_EQUAL(pageTableMapped(&memory, root, 1, PAGE_SIZE), UINT64_MAX);
}

// A space's second table: the doorway's kernel half, not the kernel's; both tables given back at its end.
TEST(aSpacesUserTableHoldsOnlyTheDoorway) {
    fakeSpacesStart(40);
    struct PageTableMemory single = fakeSpaces.tables;
    uint64_t userRoot = 0;
    REQUIRE_EQUAL(pageTableCreate(&single, &userRoot), 0);
    REQUIRE_EQUAL(pageTableMap(&single, userRoot, ENTRY_AREA_START, PHYSICAL, PAGE_SIZE, 0, PAGE_SIZE), 0);
    fakeSpaces.tables = fakePhysicalPairs(&fakeSpaces.physical);
    fakeSpaces.memory.userRoot = userRoot;
    size_t before = fakePhysicalHeld(&fakeSpaces.physical);
    struct AddressSpace *space = fakeSpaceCreate();
    CHECK_EQUAL(space->root % (2 * PAGE_SIZE), (uint64_t)0);
    REQUIRE_EQUAL(addressSpaceMapZeroed(space, USER_PAGE, PAGE_SIZE, PAGE_WRITE), 0);
    uint64_t user = space->root + PAGE_SIZE;
    struct PageTranslation translation = {};
    CHECK_EQUAL(pageTableTranslate(&single, space->root, FAKE_SPACE_KERNEL_VIRTUAL, &translation), 0);
    CHECK_EQUAL(pageTableTranslate(&single, user, FAKE_SPACE_KERNEL_VIRTUAL, &translation), -EFAULT);
    CHECK_EQUAL(pageTableTranslate(&single, user, ENTRY_AREA_START, &translation), 0);
    CHECK_EQUAL(pageTableTranslate(&single, user, USER_PAGE, &translation), 0);
    addressSpacePut(space);
    CHECK_EQUAL(fakePhysicalHeld(&fakeSpaces.physical), before);
}

// The kernel's pages the doorway maps again: scattered, so a range taken as contiguous shows.
static constexpr uint64_t KERNEL_PAGES = 0xffffffff80000000;
static constexpr unsigned CORES = 4;
static constexpr uint64_t PAGES_A_CORE = 12;

static uint64_t physicalOf(uint64_t page) {
    return PHYSICAL + page * 3 * PAGE_SIZE;
}

static uint32_t pickHighest(void *, uint32_t bound) {
    return bound - 1;
}

static struct EntryAreas startAreas(void) {
    struct EntryAreas areas = {.tables = &memory, .kernelRoot = startSingle(), .cores = CORES};
    for (uint64_t page = 0; page < PAGES_A_CORE * CORES; page++) {
        uint64_t virtual = KERNEL_PAGES + page * PAGE_SIZE;
        REQUIRE_EQUAL(
            pageTableMap(&memory, areas.kernelRoot, virtual, physicalOf(page), PAGE_SIZE, PAGE_WRITE, PAGE_SIZE), 0);
    }
    REQUIRE_EQUAL(entryAreasStart(&areas), 0);
    return areas;
}

// Core number's pages among them: its tables, its entry stack, then its IST stacks.
static struct EntryAreaCore coreOf(unsigned number) {
    uintptr_t first = KERNEL_PAGES + number * PAGES_A_CORE * PAGE_SIZE;
    struct EntryAreaCore core = {.number = number, .tables = first, .entryStack = first + PAGE_SIZE};
    for (size_t index = 0; index < ENTRY_AREA_IST_STACKS; index++) {
        core.istStacks[index] = first + (2 + index * ENTRY_AREA_IST_PAGES) * PAGE_SIZE;
    }
    return core;
}

static void checkPage(uint64_t root, uint64_t virtual, uint64_t page, uint64_t rights) {
    struct PageTranslation translation = {};
    REQUIRE_EQUAL(pageTableTranslate(&memory, root, virtual, &translation), 0);
    CHECK_EQUAL(translation.physical, physicalOf(page));
    CHECK_EQUAL(translation.flags & (PAGE_WRITE | PAGE_NO_EXECUTE | PAGE_USER | PAGE_GLOBAL), rights);
}

// Core 1's area at start, seen through root: the guard below each stack is a page left unmapped.
static void checkAreaOfCore1(uint64_t root, uint64_t start) {
    const uint64_t stackRights = PAGE_WRITE | PAGE_NO_EXECUTE | PAGE_GLOBAL;
    checkPage(root, start + 1 * PAGE_SIZE, 13, stackRights);
    checkPage(root, start + 2 * PAGE_SIZE, 12, PAGE_NO_EXECUTE | PAGE_GLOBAL);
    CHECK_EQUAL(entryAreaTables(start), start + 2 * PAGE_SIZE);
    CHECK_EQUAL(entryAreaIstStack(start, 3), start + 13 * PAGE_SIZE);
    checkPage(root, start + 4 * PAGE_SIZE, 14, stackRights);
    checkPage(root, start + 5 * PAGE_SIZE, 15, stackRights);
    checkPage(root, start + 13 * PAGE_SIZE, 20, stackRights);
    checkPage(root, start + 14 * PAGE_SIZE, 21, stackRights);
    const uint64_t guards[] = {0, 3, 6, 9, 12, 15};
    for (size_t index = 0; index < sizeof(guards) / sizeof(guards[0]); index++) {
        CHECK_EQUAL(pageTableMapped(&memory, root, start + guards[index] * PAGE_SIZE, PAGE_SIZE), (uint64_t)0);
    }
}

TEST(aCoresEntryAreaIsInBothTables) {
    struct EntryAreas areas = startAreas();
    const struct EntryAreaCore core = coreOf(1);
    uint64_t start = 0;
    REQUIRE_EQUAL(entryAreasAddCore(&areas, &core, &start), 0);
    // nokaslr: core 1's is the second, after the IDT's page.
    CHECK_EQUAL(start, ENTRY_AREA_START + (1 + ENTRY_AREA_CORE_PAGES) * PAGE_SIZE);
    checkAreaOfCore1(areas.kernelRoot, start);
    checkAreaOfCore1(areas.userRoot, start);
    // The tables' page where GS reaches it, and nothing else of the kernel.
    checkPage(areas.userRoot, core.tables, 12, PAGE_WRITE | PAGE_NO_EXECUTE);
    CHECK_EQUAL(kernelHalfMapped(areas.userRoot), ENTRY_AREA_CORE_MAPPED * PAGE_SIZE);
    CHECK_EQUAL(areas.added, 1u);
}

TEST(theIdtAndTheEntryCodeAreShared) {
    struct EntryAreas areas = startAreas();
    REQUIRE_EQUAL(entryAreasAddIdt(&areas, KERNEL_PAGES + 5 * PAGE_SIZE), 0);
    checkPage(areas.userRoot, ENTRY_AREA_START, 5, PAGE_NO_EXECUTE | PAGE_GLOBAL);
    REQUIRE_EQUAL(entryAreasShare(&areas, KERNEL_PAGES + 7 * PAGE_SIZE, 2 * PAGE_SIZE, 0), 0);
    checkPage(areas.userRoot, KERNEL_PAGES + 7 * PAGE_SIZE, 7, 0);
    checkPage(areas.userRoot, KERNEL_PAGES + 8 * PAGE_SIZE, 8, 0);
    CHECK_EQUAL(kernelHalfMapped(areas.userRoot), 3 * PAGE_SIZE);
    CHECK_EQUAL(entryAreasShare(&areas, KERNEL_PAGES - PAGE_SIZE, PAGE_SIZE, 0), -EFAULT);
}

// Random places: each core within its own share, the last one's highest still inside the slot.
TEST(randomEntryAreasNeverMeet) {
    struct EntryAreas areas = startAreas();
    areas.pick = pickHighest;
    uint64_t previous = ENTRY_AREA_START;
    for (unsigned number = 0; number < CORES; number++) {
        const struct EntryAreaCore core = coreOf(number);
        uint64_t start = 0;
        REQUIRE_EQUAL(entryAreasAddCore(&areas, &core, &start), 0);
        // Nearly a quarter of the slot above the one before.
        CHECK(start - previous > ENTRY_AREA_SIZE / CORES - PAGE_SIZE_2M);
        previous = start;
    }
    uint64_t end = previous - ENTRY_AREA_START + ENTRY_AREA_CORE_PAGES * PAGE_SIZE;
    CHECK(end <= ENTRY_AREA_SIZE);
    CHECK(end > ENTRY_AREA_SIZE - PAGE_SIZE_2M);
    const struct EntryAreaCore past = {.number = CORES};
    uint64_t start = 0;
    CHECK_EQUAL(entryAreasAddCore(&areas, &past, &start), -EINVAL);
}

// A stack the kernel does not map, then no memory for the last table: the area is empty again, its core not counted,
// and can be added once there is memory.
TEST(aFailedEntryAreaLeavesNothing) {
    struct EntryAreas areas = startAreas();
    struct EntryAreaCore core = coreOf(0);
    core.istStacks[3] = KERNEL_PAGES - PAGE_SIZE_2M;
    uint64_t start = 0;
    CHECK_EQUAL(entryAreasAddCore(&areas, &core, &start), -EFAULT);
    CHECK_EQUAL(kernelHalfMapped(areas.userRoot), (uint64_t)0);
    CHECK_EQUAL(areas.added, 0u);
    fake.most = fake.used;
    core = coreOf(0);
    CHECK_EQUAL(entryAreasAddCore(&areas, &core, &start), -ENOMEM);
    CHECK_EQUAL(kernelHalfMapped(areas.userRoot), (uint64_t)0);
    fake.most = FAKE_PHYSICAL_PAGES;
    CHECK_EQUAL(entryAreasAddCore(&areas, &core, &start), 0);
}
