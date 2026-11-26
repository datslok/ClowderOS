#include "mm/buddy.h"

#include "lib/errno.h"
#include "lib/memory.h"
#include "mm/layout.h"

static bool initOnAlloc = true;

static const struct Setting BUDDY_SETTINGS[] = {
    {.name = "init_on_alloc", .type = SETTING_BOOL, .variable = &initOnAlloc},
};
const struct SettingsTable buddySettings = SETTINGS_TABLE(BUDDY_SETTINGS);

bool buddyInitOnAlloc(void) {
    return initOnAlloc;
}

static enum BuddyPool poolOf(uint64_t page) {
    return page * PAGE_SIZE < BUDDY_LOW_END ? BUDDY_POOL_LOW : BUDDY_POOL_HIGH;
}

// The block at page goes first on its order's list: the most recently freed is reused first, likeliest in the caches.
static void push(struct Buddy *buddy, enum BuddyPool pool, uint64_t page, unsigned order) {
    struct Page *record = &buddy->setup.pages[page];
    struct Page *first = buddy->free[pool][order];
    *record = (struct Page){.next = first, .previous = nullptr, .state = PAGE_FREE, .order = (uint8_t)order};
    if (first != nullptr) {
        first->previous = record;
    }
    buddy->free[pool][order] = record;
}

static void unlink(struct Buddy *buddy, enum BuddyPool pool, struct Page *record) {
    if (record->previous != nullptr) {
        record->previous->next = record->next;
    } else {
        buddy->free[pool][record->order] = record->next;
    }
    if (record->next != nullptr) {
        record->next->previous = record->previous;
    }
}

// Frees the block of 2^order pages at page, merged with its buddy while that is a free block of the same order; the
// upper half's first page is then inside the merged block. The buddy's record is always mapped: the per-page array
// holds whole 4 MiB blocks (mm/page_array.h), and a hole's or a reserved page's record never says free.
static void freeBlock(struct Buddy *buddy, uint64_t page, unsigned order) {
    enum BuddyPool pool = poolOf(page);
    buddy->freePages[pool] += 1ull << order;
    while (order < PAGE_MAX_ORDER) {
        struct Page *other = &buddy->setup.pages[page ^ (1ull << order)];
        if (other->state != PAGE_FREE || other->order != order) {
            break;
        }
        unlink(buddy, pool, other);
        buddy->setup.pages[page | (1ull << order)].state = PAGE_INSIDE;
        page &= ~(1ull << order);
        order++;
    }
    push(buddy, pool, page, order);
}

// The smallest free block of at least 2^order pages in pool, split down to that size, the upper halves freed.
static int take(struct Buddy *buddy, enum BuddyPool pool, unsigned order, uint64_t *physical) {
    unsigned found = order;
    while (found <= PAGE_MAX_ORDER && buddy->free[pool][found] == nullptr) {
        found++;
    }
    if (found > PAGE_MAX_ORDER) {
        return -ENOMEM;
    }
    struct Page *record = buddy->free[pool][found];
    unlink(buddy, pool, record);
    uint64_t page = (uint64_t)(record - buddy->setup.pages);
    while (found > order) {
        found--;
        push(buddy, pool, page + (1ull << found), found);
    }
    record->state = PAGE_USED;
    record->order = (uint8_t)order;
    buddy->freePages[pool] -= 1ull << order;
    *physical = page * PAGE_SIZE;
    return 0;
}

void buddyInit(struct Buddy *buddy, const struct BuddySetup *setup) {
    *buddy = (struct Buddy){.setup = *setup};
}

void buddyAdd(struct Buddy *buddy, uint64_t base, uint64_t end) {
    if (base < LOWEST_USABLE_ADDRESS) {
        base = LOWEST_USABLE_ADDRESS;
    }
    uint64_t page = (base + PAGE_SIZE - 1) / PAGE_SIZE;
    uint64_t endPage = end / PAGE_SIZE;
    while (page < endPage) {
        unsigned order = 0;
        while (order < PAGE_MAX_ORDER && page % (2ull << order) == 0 && page + (2ull << order) <= endPage) {
            order++;
        }
        for (uint64_t inside = page + 1; inside < page + (1ull << order); inside++) {
            buddy->setup.pages[inside].state = PAGE_INSIDE;
        }
        freeBlock(buddy, page, order);
        page += 1ull << order;
    }
}

int buddyAllocate(struct Buddy *buddy, unsigned order, unsigned flags, uint64_t *physical) {
    if (order > PAGE_MAX_ORDER || (flags & ~(BUDDY_LOW | BUDDY_ZERO)) != 0) {
        return -EINVAL;
    }
    bool taken = (flags & BUDDY_LOW) == 0 && take(buddy, BUDDY_POOL_HIGH, order, physical) == 0;
    if (!taken) {
        int error = take(buddy, BUDDY_POOL_LOW, order, physical);
        if (error != 0) {
            return error;
        }
    }
    if (buddy->setup.zeroEverything || (flags & BUDDY_ZERO) != 0) {
        memset(buddy->setup.reach(buddy->setup.context, *physical), 0, PAGE_SIZE << order);
    }
    return 0;
}

// Whether a free of the block at page of order is one buddyAllocate handed out; why not otherwise. Records past
// setup.records are never read: in the kernel nothing is mapped there.
static bool freeIsGood(const struct Buddy *buddy, uint64_t physical, unsigned order, enum BuddyBadFree *why) {
    if (order > PAGE_MAX_ORDER) {
        *why = BUDDY_BAD_ORDER;
        return false;
    }
    if (physical % (PAGE_SIZE << order) != 0) {
        *why = BUDDY_MISALIGNED;
        return false;
    }
    uint64_t page = physical / PAGE_SIZE;
    if (page >= buddy->setup.records) {
        *why = BUDDY_NOT_RAM;
        return false;
    }
    const struct Page *record = &buddy->setup.pages[page];
    if (record->state == PAGE_ABSENT) {
        *why = BUDDY_NOT_RAM;
    } else if (record->state == PAGE_RESERVED) {
        *why = BUDDY_RESERVED;
    } else if (record->state == PAGE_FREE) {
        *why = BUDDY_ALREADY_FREE;
    } else if (record->state == PAGE_INSIDE) {
        *why = BUDDY_INSIDE_A_BLOCK;
    } else if (record->order != order) {
        *why = BUDDY_WRONG_ORDER;
    } else {
        return true;
    }
    return false;
}

void buddyFree(struct Buddy *buddy, uint64_t physical, unsigned order) {
    enum BuddyBadFree why = BUDDY_BAD_ORDER;
    if (!freeIsGood(buddy, physical, order, &why)) {
        buddy->setup.badFree(buddy->setup.context, physical, order, why);
        return;
    }
    freeBlock(buddy, physical / PAGE_SIZE, order);
}

const char *buddyBadFreeName(enum BuddyBadFree why) {
    switch (why) {
    case BUDDY_BAD_ORDER:
        return "an order past 10";
    case BUDDY_MISALIGNED:
        return "not at a multiple of its size";
    case BUDDY_NOT_RAM:
        return "not RAM";
    case BUDDY_RESERVED:
        return "never the buddy's";
    case BUDDY_ALREADY_FREE:
        return "already free";
    case BUDDY_INSIDE_A_BLOCK:
        return "not a block's first page";
    case BUDDY_WRONG_ORDER:
        return "not the order it was handed out with";
    }
    return "unknown";
}

uint64_t buddyFreePages(const struct Buddy *buddy) {
    return buddy->freePages[BUDDY_POOL_HIGH] + buddy->freePages[BUDDY_POOL_LOW];
}

uint64_t buddyFreeLowPages(const struct Buddy *buddy) {
    return buddy->freePages[BUDDY_POOL_LOW];
}
