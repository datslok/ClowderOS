#include "page_table_helpers.h"

#include "lib/errno.h"
#include "test.h"

#include <string.h>

void fakePhysicalInit(struct FakePhysical *fake, size_t most) {
    fake->used = 0;
    fake->most = most < FAKE_PHYSICAL_PAGES ? most : FAKE_PHYSICAL_PAGES;
}

// Zeroed, as PageTableMemory promises: a table's entries start not present.
static int allocate(void *context, uint64_t *physical) {
    struct FakePhysical *fake = context;
    if (fake->used == fake->most) {
        return -ENOMEM;
    }
    memset(fake->pages[fake->used], 0, PAGE_SIZE);
    *physical = FAKE_PHYSICAL_BASE + fake->used * PAGE_SIZE;
    fake->used++;
    return 0;
}

// Only the pages handed out are tables: reaching any other address is a bug in the code tested (a huge page followed
// as a table), so the test stops with a failure instead of the program crashing.
static void *reach(void *context, uint64_t physical) {
    struct FakePhysical *fake = context;
    size_t index = (physical - FAKE_PHYSICAL_BASE) / PAGE_SIZE;
    bool isTable = physical >= FAKE_PHYSICAL_BASE && physical % PAGE_SIZE == 0 && index < fake->used;
    REQUIRE(isTable);
    return fake->pages[index];
}

struct PageTableMemory fakePhysicalMemory(struct FakePhysical *fake) {
    return (struct PageTableMemory){.allocate = allocate, .reach = reach, .context = fake};
}

uint64_t fakeEntry(struct FakePhysical *fake, uint64_t table, size_t index) {
    const uint64_t *entries = reach(fake, table);
    return entries[index];
}
