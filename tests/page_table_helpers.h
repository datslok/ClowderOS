// Physical pages for page-table tests: a buffer of pages, each given a made-up physical address, handed out zeroed
// through a PageTableMemory, with a limit so running out can be tested.
#pragma once

#include "arch/page.h"
#include "mm/page_table.h"

#include <stddef.h>
#include <stdint.h>

static constexpr size_t FAKE_PHYSICAL_PAGES = 128;
// The first page's made-up physical address: above 4 GiB, so an address cut to 32 bits shows.
static constexpr uint64_t FAKE_PHYSICAL_BASE = 0x100000000;

struct FakePhysical {
    alignas(PAGE_SIZE) unsigned char pages[FAKE_PHYSICAL_PAGES][PAGE_SIZE];
    // The first page's made-up physical address: FAKE_PHYSICAL_BASE, lowered by a test needing tables below 4 GiB.
    uint64_t base;
    size_t used;
    size_t most;
    // Pages given back through free and not yet handed out again; reaching one fails the test.
    bool freed[FAKE_PHYSICAL_PAGES];
    // Every free so far, of pages handed out again too.
    size_t freedCount;
};

// Empty, handing out at most most pages, none freed (at most FAKE_PHYSICAL_PAGES), from FAKE_PHYSICAL_BASE.
void fakePhysicalInit(struct FakePhysical *fake, size_t most);
struct PageTableMemory fakePhysicalMemory(struct FakePhysical *fake);
// The same, its top-level tables made as pairs, as page-table isolation wants.
struct PageTableMemory fakePhysicalPairs(struct FakePhysical *fake);
// The pages handed out and not given back.
size_t fakePhysicalHeld(const struct FakePhysical *fake);
// The raw entry at index of the table at physical.
uint64_t fakeEntry(struct FakePhysical *fake, uint64_t table, size_t index);
