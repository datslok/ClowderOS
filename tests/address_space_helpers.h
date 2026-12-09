// Address spaces on fake physical pages, for the tests of spaces (tests/address_space_test.c) and of loading programs
// into them (tests/exec_test.c): tables and user pages come from one buffer, so a test counts every page handed out.
#pragma once

#include "mm/address_space.h"
#include "page_table_helpers.h"

#include <stddef.h>
#include <stdint.h>

// A kernel address mapped in the kernel's root, and the pages the kernel takes before any space: the zero page, the
// root and its three tables below.
static constexpr uint64_t FAKE_SPACE_KERNEL_VIRTUAL = 0xffff800040000000;
static constexpr size_t FAKE_SPACE_KERNEL_PAGES = 5;
static constexpr size_t FAKE_SPACE_REGIONS = 256;
static constexpr size_t FAKE_SPACE_FLUSHES = 8;
// Linux's defaults: 256 pages, and the 64 KiB distributions set.
static constexpr uint64_t FAKE_SPACE_GUARD_GAP = 256 * 4096;
static constexpr uint64_t FAKE_SPACE_MMAP_MIN = 0x10000;
// Linux's default vm.max_map_count.
static constexpr uint64_t FAKE_SPACE_MAX_MAP_COUNT = 65530;
// 4 GiB of RAM.
static constexpr uint64_t FAKE_SPACE_RAM_PAGES = 1ull << 20;

struct FakeSpaces {
    struct FakePhysical physical;
    struct PageTableMemory tables;
    uint64_t kernelRoot;
    struct AddressSpaceMemory memory;
    // The structs handed out and freed; failing makes the next allocation fail; the last misuse reported.
    struct AddressSpace spaces[2];
    uint64_t cores[2][1];
    size_t made;
    size_t freed;
    bool failing;
    const char *problem;
    // Region records handed out (never reused) and freed; none past regionsMost (FAKE_SPACE_REGIONS to start).
    struct Region regions[FAKE_SPACE_REGIONS];
    size_t regionsMade;
    size_t regionsFreed;
    size_t regionsMost;
    // The user pages flushed from this core's TLB, the last FAKE_SPACE_FLUSHES.
    uint64_t flushed[FAKE_SPACE_FLUSHES];
    size_t flushCount;
    // This core's whole TLB flushed.
    size_t flushAllCount;
    // The flushes for freed tables, and the pages freed by the last one.
    size_t tableFlushes;
    size_t freedAtTableFlush;
    // The RAM the overcommit guess sees, in pages (FAKE_SPACE_RAM_PAGES to start).
    uint64_t ramPages;
    // The running process's limits, none but the stack's 8 MiB to start; how often a space's data passed its limit, and
    // the last such size.
    struct ResourceLimit limits[RLIM_NLIMITS];
    size_t dataLimitPasses;
    uint64_t dataBytesPassing;
    // The word random draws give, and how many were drawn.
    uint64_t randomWord;
    size_t randomDraws;
    // The cores sent off a space: how often, the last space, and the pages and regions freed by then.
    size_t leaveCalls;
    const struct AddressSpace *left;
    size_t freedAtLeave;
    size_t regionsFreedAtLeave;
};

extern struct FakeSpaces fakeSpaces;

// A kernel root with one page mapped, then room for most more pages, and fakeSpaces.memory over them.
void fakeSpacesStart(size_t most);

// A new space, the test stopped when there is none.
struct AddressSpace *fakeSpaceCreate(void);

// What virtual is mapped to in space, the test stopped when it is not mapped.
struct PageTranslation fakeSpaceTranslate(const struct AddressSpace *space, uint64_t virtual);

// The byte at user address virtual in space, as the kernel reaches it.
unsigned char *fakeSpaceByte(const struct AddressSpace *space, uint64_t virtual);

// The free room before a region, as Linux's vma_compute_gap: less a stack's guard gap.
uint64_t fakeSpaceGapBefore(const struct Region *region);

// Every region's order, gaps, the count and the page counts checked; returns the count.
size_t fakeSpaceCheckRegions(const struct AddressSpace *space);

// The region addressSpaceFindRegion gives for address is [start, end) with flags.
void fakeSpaceCheckRegion(const struct AddressSpace *space, uint64_t address, uint64_t start, uint64_t end,
                          enum RegionFlags flags);
