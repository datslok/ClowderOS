#include "page_table_helpers.h"

#include "lib/errno.h"
#include "test.h"

#include <string.h>

void fakePhysicalInit(struct FakePhysical *fake, size_t most) {
    fake->base = FAKE_PHYSICAL_BASE;
    fake->used = 0;
    memset(fake->freed, 0, sizeof(fake->freed));
    fake->freedCount = 0;
    fake->most = most < FAKE_PHYSICAL_PAGES ? most : FAKE_PHYSICAL_PAGES;
}

// The lowest freed page, or a new one: freed pages come back, as long runs free tables again and again.
static size_t pageToHandOut(const struct FakePhysical *fake) {
    for (size_t index = 0; index < fake->used; index++) {
        if (fake->freed[index]) {
            return index;
        }
    }
    return fake->used;
}

// Zeroed, as PageTableMemory promises: a table's entries start not present.
static int allocate(void *context, uint64_t *physical) {
    struct FakePhysical *fake = context;
    size_t index = pageToHandOut(fake);
    if (index == fake->most) {
        return -ENOMEM;
    }
    fake->freed[index] = false;
    fake->used += index == fake->used;
    memset(fake->pages[index], 0, PAGE_SIZE);
    *physical = fake->base + index * PAGE_SIZE;
    return 0;
}

// Only the pages handed out are tables: reaching any other address is a bug in the code tested (a huge page followed
// as a table), so the test stops with a failure instead of the program crashing.
static void *reach(void *context, uint64_t physical) {
    struct FakePhysical *fake = context;
    size_t index = (physical - fake->base) / PAGE_SIZE;
    bool isTable = physical >= fake->base && physical % PAGE_SIZE == 0 && index < fake->used;
    REQUIRE(isTable);
    REQUIRE(!fake->freed[index]);
    return fake->pages[index];
}

// A page handed out and not yet freed.
static void freePage(void *context, uint64_t physical) {
    struct FakePhysical *fake = context;
    reach(fake, physical);
    fake->freed[(physical - fake->base) / PAGE_SIZE] = true;
    fake->freedCount++;
}

struct PageTableMemory fakePhysicalMemory(struct FakePhysical *fake) {
    return (struct PageTableMemory){.allocate = allocate, .reach = reach, .free = freePage, .context = fake};
}

// Two new pages, the first at an even place, so aligned to 8 KiB; one skipped for that counts as freed.
static int allocatePair(void *context, uint64_t *physical) {
    struct FakePhysical *fake = context;
    size_t index = fake->used + fake->used % 2;
    if (index + 2 > fake->most) {
        return -ENOMEM;
    }
    if (index != fake->used) {
        fake->freed[fake->used] = true;
    }
    fake->used = index + 2;
    memset(fake->pages[index], 0, 2 * PAGE_SIZE);
    *physical = fake->base + index * PAGE_SIZE;
    return 0;
}

static void freePair(void *context, uint64_t physical) {
    freePage(context, physical);
    freePage(context, physical + PAGE_SIZE);
}

struct PageTableMemory fakePhysicalPairs(struct FakePhysical *fake) {
    struct PageTableMemory memory = fakePhysicalMemory(fake);
    memory.allocatePair = allocatePair;
    memory.freePair = freePair;
    return memory;
}

size_t fakePhysicalHeld(const struct FakePhysical *fake) {
    size_t held = 0;
    for (size_t index = 0; index < fake->used; index++) {
        held += !fake->freed[index];
    }
    return held;
}

uint64_t fakeEntry(struct FakePhysical *fake, uint64_t table, size_t index) {
    const uint64_t *entries = reach(fake, table);
    return entries[index];
}
