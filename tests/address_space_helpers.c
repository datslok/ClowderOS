#include "address_space_helpers.h"

#include "arch/paging.h"
#include "test.h"

#include <string.h>

struct FakeSpaces fakeSpaces;

static struct AddressSpace *allocateSpace(void *context) {
    (void)context;
    if (fakeSpaces.failing || fakeSpaces.made == sizeof fakeSpaces.spaces / sizeof fakeSpaces.spaces[0]) {
        return nullptr;
    }
    memset(&fakeSpaces.spaces[fakeSpaces.made], 0, sizeof fakeSpaces.spaces[0]);
    return &fakeSpaces.spaces[fakeSpaces.made++];
}

static void freeSpace(void *context, struct AddressSpace *space) {
    (void)context;
    (void)space;
    fakeSpaces.freed++;
}

static struct Region *allocateRegion(void *context) {
    (void)context;
    if (fakeSpaces.regionsMade == fakeSpaces.regionsMost) {
        return nullptr;
    }
    memset(&fakeSpaces.regions[fakeSpaces.regionsMade], 0xa5, sizeof fakeSpaces.regions[0]);
    return &fakeSpaces.regions[fakeSpaces.regionsMade++];
}

static void freeRegion(void *context, struct Region *region) {
    (void)context;
    REQUIRE(region >= fakeSpaces.regions && region < fakeSpaces.regions + fakeSpaces.regionsMade);
    // Poisoned, so a walk reading a freed record goes astray.
    memset(region, 0x5a, sizeof *region);
    fakeSpaces.regionsFreed++;
}

static void referenceBroken(void *context, struct AddressSpace *space, const char *what) {
    (void)context;
    (void)space;
    fakeSpaces.problem = what;
}

static void flushPage(void *context, uint64_t virtual) {
    (void)context;
    fakeSpaces.flushed[fakeSpaces.flushCount++ % FAKE_SPACE_FLUSHES] = virtual;
}

static void flushAll(void *context) {
    (void)context;
    fakeSpaces.flushAllCount++;
}

static uint64_t totalPages(void *context) {
    (void)context;
    return fakeSpaces.ramPages;
}

static uint64_t randomWord(void *context) {
    (void)context;
    fakeSpaces.randomDraws++;
    return fakeSpaces.randomWord;
}

void fakeSpacesStart(size_t most) {
    fakePhysicalInit(&fakeSpaces.physical, most);
    fakeSpaces.tables = fakePhysicalMemory(&fakeSpaces.physical);
    uint64_t zeroPage = 0;
    REQUIRE_EQUAL(fakeSpaces.tables.allocate(fakeSpaces.tables.context, &zeroPage), 0);
    fakeSpaces.flushCount = 0;
    fakeSpaces.flushAllCount = 0;
    REQUIRE_EQUAL(pageTableCreate(&fakeSpaces.tables, &fakeSpaces.kernelRoot), 0);
    REQUIRE_EQUAL(pageTableMap(&fakeSpaces.tables, fakeSpaces.kernelRoot, FAKE_SPACE_KERNEL_VIRTUAL, 0x80000000,
                               PAGE_SIZE, PAGE_WRITE, PAGE_SIZE),
                  0);
    fakeSpaces.made = 0;
    fakeSpaces.freed = 0;
    fakeSpaces.failing = false;
    fakeSpaces.problem = nullptr;
    fakeSpaces.regionsMade = 0;
    fakeSpaces.regionsFreed = 0;
    fakeSpaces.regionsMost = FAKE_SPACE_REGIONS;
    fakeSpaces.ramPages = FAKE_SPACE_RAM_PAGES;
    fakeSpaces.randomWord = 0;
    fakeSpaces.randomDraws = 0;
    fakeSpaces.memory = (struct AddressSpaceMemory){
        .tables = &fakeSpaces.tables,
        .pages = &fakeSpaces.tables,
        .kernelRoot = fakeSpaces.kernelRoot,
        .allocate = allocateSpace,
        .free = freeSpace,
        .allocateRegion = allocateRegion,
        .freeRegion = freeRegion,
        .referenceBroken = referenceBroken,
        .zeroPage = zeroPage,
        .flushPage = flushPage,
        .flushAll = flushAll,
        .stackGuardGap = FAKE_SPACE_GUARD_GAP,
        .mmapMinAddress = FAKE_SPACE_MMAP_MIN,
        .maxMapCount = FAKE_SPACE_MAX_MAP_COUNT,
        .totalPages = totalPages,
        .random = randomWord,
        .context = nullptr,
    };
}

struct AddressSpace *fakeSpaceCreate(void) {
    struct AddressSpace *space = nullptr;
    REQUIRE_EQUAL(addressSpaceCreate(&fakeSpaces.memory, &space), 0);
    REQUIRE(space != nullptr);
    return space;
}

struct PageTranslation fakeSpaceTranslate(const struct AddressSpace *space, uint64_t virtual) {
    struct PageTranslation translation = {};
    REQUIRE_EQUAL(pageTableTranslate(&fakeSpaces.tables, space->root, virtual, &translation), 0);
    return translation;
}

unsigned char *fakeSpaceByte(const struct AddressSpace *space, uint64_t virtual) {
    struct PageTranslation translation = fakeSpaceTranslate(space, virtual);
    return (unsigned char *)fakeSpaces.tables.reach(fakeSpaces.tables.context,
                                                    translation.physical & ~(PAGE_SIZE - 1)) +
           virtual % PAGE_SIZE;
}
