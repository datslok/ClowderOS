#include "mm/buddy.h"

#include "lib/errno.h"
#include "mm/layout.h"

static enum BuddyPool poolOf(uint64_t page) {
    return page * PAGE_SIZE < BUDDY_LOW_END ? BUDDY_POOL_LOW : BUDDY_POOL_HIGH;
}

// The block at page goes first on its order's list: the most recently freed is reused first, likeliest in the caches.
static void push(struct Buddy *buddy, enum BuddyPool pool, uint64_t page, unsigned order) {
    struct Page *record = &buddy->pages[page];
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

// Frees the block of 2^order pages at page, merged with its buddy while that is a free block of the same order. The
// buddy's record is always mapped: the per-page array holds whole 4 MiB blocks (mm/page_array.h), and a hole's or a
// reserved page's record never says free.
static void freeBlock(struct Buddy *buddy, uint64_t page, unsigned order) {
    enum BuddyPool pool = poolOf(page);
    buddy->freePages[pool] += 1ull << order;
    while (order < PAGE_MAX_ORDER) {
        struct Page *other = &buddy->pages[page ^ (1ull << order)];
        if (other->state != PAGE_FREE || other->order != order) {
            break;
        }
        unlink(buddy, pool, other);
        other->state = PAGE_USED;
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
    uint64_t page = (uint64_t)(record - buddy->pages);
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

void buddyInit(struct Buddy *buddy, struct Page *pages) {
    *buddy = (struct Buddy){.pages = pages};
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
        freeBlock(buddy, page, order);
        page += 1ull << order;
    }
}

int buddyAllocate(struct Buddy *buddy, unsigned order, unsigned flags, uint64_t *physical) {
    if (order > PAGE_MAX_ORDER || (flags & ~BUDDY_LOW) != 0) {
        return -EINVAL;
    }
    if ((flags & BUDDY_LOW) == 0 && take(buddy, BUDDY_POOL_HIGH, order, physical) == 0) {
        return 0;
    }
    return take(buddy, BUDDY_POOL_LOW, order, physical);
}

void buddyFree(struct Buddy *buddy, uint64_t physical, unsigned order) {
    freeBlock(buddy, physical / PAGE_SIZE, order);
}

uint64_t buddyFreePages(const struct Buddy *buddy) {
    return buddy->freePages[BUDDY_POOL_HIGH] + buddy->freePages[BUDDY_POOL_LOW];
}

uint64_t buddyFreeLowPages(const struct Buddy *buddy) {
    return buddy->freePages[BUDDY_POOL_LOW];
}
