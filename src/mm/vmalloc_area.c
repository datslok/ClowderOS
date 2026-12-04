#include "mm/vmalloc_area.h"

#include "arch/paging.h"
#include "lib/errno.h"

static struct VmallocRange *rangeOf(struct RbNode *node) {
    return node != nullptr ? RB_ENTRY(node, struct VmallocRange, node) : nullptr;
}

static uint64_t largestOf(struct RbNode *node) {
    return node != nullptr ? rangeOf(node)->largestBelow : 0;
}

static void updateLargest(struct RbNode *node) {
    struct VmallocRange *range = rangeOf(node);
    uint64_t largest = range->end - range->start;
    largest = largestOf(node->left) > largest ? largestOf(node->left) : largest;
    range->largestBelow = largestOf(node->right) > largest ? largestOf(node->right) : largest;
}

// After a free range shrank or grew in place: its own value and every one above it.
static void updateUp(struct VmallocRange *range) {
    for (struct RbNode *node = &range->node; node != nullptr; node = rbParent(node)) {
        updateLargest(node);
    }
}

// By start; the two trees' ranges never overlap, so no two starts are equal.
static void insertByStart(struct RbTree *tree, struct VmallocRange *range, RbUpdate *update) {
    struct RbNode *parent = nullptr;
    struct RbNode **link = &tree->root;
    while (*link != nullptr) {
        parent = *link;
        link = range->start < rangeOf(parent)->start ? &parent->left : &parent->right;
    }
    range->node = (struct RbNode){};
    range->largestBelow = range->end - range->start;
    rbInsert(tree, &range->node, parent, link, update);
}

// The range starting at or before address, the last such; nullptr when none does.
static struct VmallocRange *rangeAtOrBefore(const struct RbTree *tree, uint64_t address) {
    struct VmallocRange *found = nullptr;
    for (struct RbNode *node = tree->root; node != nullptr;) {
        struct VmallocRange *range = rangeOf(node);
        if (range->start <= address) {
            found = range;
            node = node->right;
        } else {
            node = node->left;
        }
    }
    return found;
}

// What a purge did: whether it flushed, and the pages the owners gave back.
struct Purge {
    bool flushed;
    uint64_t pages;
};

static struct Purge purge(struct VmallocArea *area);

// How far into the range its first address at phase modulo align lies.
static uint64_t offsetIn(const struct VmallocRange *range, uint64_t align, uint64_t phase) {
    return (phase - range->start) & (align - 1);
}

static bool fits(const struct VmallocRange *range, uint64_t length, uint64_t align, uint64_t phase) {
    uint64_t offset = offsetIn(range, align, phase);
    return offset <= range->end - range->start && range->end - range->start - offset >= length;
}

// Linux's find_vmap_lowest_match: down to the left while a subtree there holds a range of search bytes, which surely
// fits; otherwise this range, if it fits; otherwise the right, which then holds one. One walk down, O(log n).
static struct VmallocRange *lowestFit(const struct VmallocArea *area, uint64_t length, uint64_t search, uint64_t align,
                                      uint64_t phase) {
    struct RbNode *node = area->free.root;
    if (largestOf(node) < search) {
        return nullptr;
    }
    while (true) {
        if (largestOf(node->left) >= search) {
            node = node->left;
        } else if (fits(rangeOf(node), length, align, phase)) {
            return rangeOf(node);
        } else {
            node = node->right;
        }
    }
}

// Records had before the lock, as Linux's preload_this_cpu_lock: carve takes from them, the rest go back after.
struct Spares {
    struct VmallocRange *records[2];
    unsigned count;
};

static struct VmallocRange *takeSpare(struct Spares *spares) {
    return spares->records[--spares->count];
}

// Up to needed records, outside the lock: false when the allocator runs out, with what was had kept.
static bool getSpares(struct VmallocArea *area, struct Spares *spares, unsigned needed) {
    while (spares->count < needed) {
        struct VmallocRange *record = area->setup.allocateRecord(area->setup.context);
        if (record == nullptr) {
            return false;
        }
        spares->records[spares->count++] = record;
    }
    return true;
}

static void freeSpares(struct VmallocArea *area, struct Spares *spares) {
    while (spares->count > 0) {
        area->setup.freeRecord(area->setup.context, takeSpare(spares));
    }
}

// The records carve needs for [start, end) of free: one for the busy range unless it is the whole free one, one more
// for the free range after it when it splits it.
static unsigned recordsNeeded(const struct VmallocRange *free, uint64_t start, uint64_t end) {
    bool atStart = start == free->start;
    bool atEnd = end == free->end;
    return (!atStart || !atEnd) + (!atStart && !atEnd);
}

// Hands out [start, end) of the free range around it, with recordsNeeded spares: the free range shrinks, or splits
// around it, or, wholly used, moves to the busy tree as the record.
static void carve(struct VmallocArea *area, struct VmallocRange *free, uint64_t start, uint64_t end,
                  struct Spares *spares) {
    bool atStart = start == free->start;
    bool atEnd = end == free->end;
    struct VmallocRange *busy = atStart && atEnd ? free : takeSpare(spares);
    struct VmallocRange *after = !atStart && !atEnd ? takeSpare(spares) : nullptr;
    if (atStart && atEnd) {
        rbErase(&area->free, &free->node, updateLargest);
    } else if (atStart) {
        free->start = end;
        updateUp(free);
    } else {
        uint64_t freeEnd = free->end;
        free->end = start;
        updateUp(free);
        if (after != nullptr) {
            *after = (struct VmallocRange){.start = end, .end = freeEnd};
            insertByStart(&area->free, after, updateLargest);
        }
    }
    *busy = (struct VmallocRange){.start = start, .end = end};
    insertByStart(&area->busy, busy, nullptr);
    area->freeBytes -= end - start;
    area->busyRanges++;
}

// A request: length bytes, a guard page included; either the lowest start at phase modulo align that fits, found
// within search bytes, or the fixed start given.
struct Request {
    uint64_t length;
    uint64_t search;
    uint64_t align;
    uint64_t phase;
    bool fixed;
    uint64_t start;
};

// The lock held: the free range the request takes from, its start set; nullptr when none fits.
static struct VmallocRange *findFree(struct VmallocArea *area, struct Request *request) {
    if (request->fixed) {
        struct VmallocRange *free = rangeAtOrBefore(&area->free, request->start);
        return free != nullptr && free->end >= request->start + request->length ? free : nullptr;
    }
    struct VmallocRange *free = lowestFit(area, request->length, request->search, request->align, request->phase);
    if (free != nullptr) {
        request->start = free->start + offsetIn(free, request->align, request->phase);
    }
    return free;
}

// The request handed out: each walk under the lock carves if the spares had cover it, else the lock is left, the
// records got, and the walk made again, as the area may have changed meanwhile. 0, notFound when nothing fits, or
// -ENOMEM when no record is left.
static int handOut(struct VmallocArea *area, struct Request *request, int notFound) {
    struct Spares spares = {};
    int error = 0;
    while (true) {
        uint64_t flags = spinLockIrqSave(&area->lock);
        struct VmallocRange *free = findFree(area, request);
        unsigned needed = free != nullptr ? recordsNeeded(free, request->start, request->start + request->length) : 0;
        bool carved = free != nullptr && needed <= spares.count;
        if (carved) {
            carve(area, free, request->start, request->start + request->length, &spares);
        }
        spinUnlockIrqRestore(&area->lock, flags);
        if (free == nullptr || carved) {
            error = carved ? 0 : notFound;
            break;
        }
        if (!getSpares(area, &spares, needed)) {
            error = -ENOMEM;
            break;
        }
    }
    freeSpares(area, &spares);
    return error;
}

int vmallocAreaInit(struct VmallocArea *area, const struct VmallocSetup *setup) {
    uint64_t start = setup->start;
    uint64_t size = setup->size;
    if (size == 0 || start % PAGE_SIZE != 0 || size % PAGE_SIZE != 0 || start + size < start) {
        return -EINVAL;
    }
    *area = (struct VmallocArea){.setup = *setup};
    struct VmallocRange *whole = setup->allocateRecord(setup->context);
    if (whole == nullptr) {
        return -ENOMEM;
    }
    *whole = (struct VmallocRange){.start = setup->start, .end = setup->start + setup->size};
    insertByStart(&area->free, whole, updateLargest);
    area->freeBytes = setup->size;
    return 0;
}

// size in whole pages and the guard page after them; 0 for a size of 0 or one past the area's.
static uint64_t lengthOf(const struct VmallocArea *area, uint64_t size) {
    if (size == 0 || size > area->setup.size) {
        return 0;
    }
    return ((size + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1)) + PAGE_SIZE;
}

int vmallocAreaReserve(struct VmallocArea *area, uint64_t size, uint64_t align, uint64_t phase, uint64_t *address) {
    if (size == 0 || align < PAGE_SIZE || (align & (align - 1)) != 0 || phase % PAGE_SIZE != 0 || phase >= align) {
        return -EINVAL;
    }
    uint64_t length = lengthOf(area, size);
    // Linux searches for size + align - 1; every start here is page-aligned, so align - a page is enough.
    uint64_t search = length + (align - PAGE_SIZE);
    if (length == 0 || align > area->setup.size || search > area->setup.size) {
        return -ENOMEM;
    }
    struct Request request = {.length = length, .search = search, .align = align, .phase = phase};
    int error = handOut(area, &request, -ENOMEM);
    if (error == -ENOMEM && __atomic_load_n(&area->waitingRanges, __ATOMIC_RELAXED) != 0 && purge(area).flushed) {
        error = handOut(area, &request, -ENOMEM);
    }
    *address = error == 0 ? request.start : *address;
    return error;
}

int vmallocAreaTake(struct VmallocArea *area, uint64_t start, uint64_t size) {
    uint64_t length = lengthOf(area, size);
    uint64_t areaEnd = area->setup.start + area->setup.size;
    if (start % PAGE_SIZE != 0 || length == 0 || start < area->setup.start || start >= areaEnd ||
        length > areaEnd - start) {
        return -EINVAL;
    }
    struct Request request = {.length = length, .fixed = true, .start = start};
    return handOut(area, &request, -EBUSY);
}

// The lock held.
static struct VmallocRange *busyAt(const struct VmallocArea *area, uint64_t address) {
    struct VmallocRange *range = rangeAtOrBefore(&area->busy, address);
    return range != nullptr && range->start == address ? range : nullptr;
}

struct VmallocRange *vmallocAreaFind(struct VmallocArea *area, uint64_t address) {
    uint64_t flags = spinLockIrqSave(&area->lock);
    struct VmallocRange *range = busyAt(area, address);
    spinUnlockIrqRestore(&area->lock, flags);
    return range;
}

void vmallocAreaSetUse(struct VmallocArea *area, uint64_t address, enum VmallocUse use, void *owner) {
    uint64_t flags = spinLockIrqSave(&area->lock);
    struct VmallocRange *range = busyAt(area, address);
    if (range != nullptr) {
        range->use = use;
        range->owner = owner;
    }
    spinUnlockIrqRestore(&area->lock, flags);
}

struct VmallocRange *vmallocAreaClaim(struct VmallocArea *area, uint64_t address, enum VmallocUse use) {
    uint64_t flags = spinLockIrqSave(&area->lock);
    struct VmallocRange *range = busyAt(area, address);
    if (range != nullptr && range->use == use && !range->claimed) {
        range->claimed = true;
    } else {
        range = nullptr;
    }
    spinUnlockIrqRestore(&area->lock, flags);
    return range;
}

// The range at address back with the free ones beside it, the lock held: its size, the guard page not counted.
static uint64_t release(struct VmallocArea *area, struct VmallocRange *range) {
    rbErase(&area->busy, &range->node, nullptr);
    range->use = VMALLOC_USE_NONE;
    range->owner = nullptr;
    area->busyRanges--;
    area->freeBytes += range->end - range->start;
    uint64_t size = range->end - range->start - PAGE_SIZE;
    // Free ranges never touch, so the one before can end at its start and the one after begin at its end.
    struct VmallocRange *before = rangeAtOrBefore(&area->free, range->start);
    struct VmallocRange *after = before != nullptr ? rangeOf(rbNext(&before->node)) : rangeOf(rbFirst(&area->free));
    bool joinBefore = before != nullptr && before->end == range->start;
    bool joinAfter = after != nullptr && after->start == range->end;
    if (joinBefore && joinAfter) {
        before->end = after->end;
        rbErase(&area->free, &after->node, updateLargest);
        updateUp(before);
        area->setup.freeRecord(area->setup.context, after);
        area->setup.freeRecord(area->setup.context, range);
    } else if (joinBefore) {
        before->end = range->end;
        updateUp(before);
        area->setup.freeRecord(area->setup.context, range);
    } else if (joinAfter) {
        after->start = range->start;
        updateUp(after);
        area->setup.freeRecord(area->setup.context, range);
    } else {
        insertByStart(&area->free, range, updateLargest);
    }
    return size;
}

// badFree told outside the lock: it panics in the kernel, which must not hold the area.
uint64_t vmallocAreaRelease(struct VmallocArea *area, uint64_t address) {
    uint64_t flags = spinLockIrqSave(&area->lock);
    struct VmallocRange *range = busyAt(area, address);
    uint64_t size = range != nullptr ? release(area, range) : 0;
    spinUnlockIrqRestore(&area->lock, flags);
    if (range == nullptr) {
        area->setup.badFree(area->setup.context, address);
    }
    return size;
}

uint64_t vmallocWaitingMost(unsigned cores) {
    const uint64_t pages = 32 * 1024 * 1024 / PAGE_SIZE;
    unsigned fls = cores == 0 ? 1 : 32 - (unsigned)__builtin_clz(cores);
    return fls * pages;
}

void vmallocAreaWait(struct VmallocArea *area, struct VmallocRange *range) {
    uint64_t most = area->setup.waitingMost(area->setup.context);
    uint64_t flags = spinLockIrqSave(&area->lock);
    range->nextWaiting = area->waiting;
    area->waiting = range;
    area->waitingPages += (range->end - range->start) / PAGE_SIZE - 1;
    area->waitingRanges++;
    bool over = area->waitingPages > most;
    spinUnlockIrqRestore(&area->lock, flags);
    if (over) {
        purge(area);
    }
}

// The list taken whole, so frees meanwhile wait for the next purge; flushed outside the lock, as the flush waits for
// the other cores; put back whole when the flush cannot reach them.
static struct Purge purge(struct VmallocArea *area) {
    uint64_t flags = spinLockIrqSave(&area->lock);
    struct VmallocRange *list = area->waiting;
    uint64_t pages = area->waitingPages;
    uint64_t ranges = area->waitingRanges;
    area->waiting = nullptr;
    area->waitingPages = 0;
    area->waitingRanges = 0;
    spinUnlockIrqRestore(&area->lock, flags);
    if (list == nullptr) {
        return (struct Purge){};
    }
    uint64_t low = UINT64_MAX;
    uint64_t high = 0;
    struct VmallocRange *last = list;
    for (struct VmallocRange *range = list; range != nullptr; range = range->nextWaiting) {
        low = range->start < low ? range->start : low;
        high = range->end > high ? range->end : high;
        last = range;
    }
    if (!tlbTryFlushKernelRange(area->setup.tlb, low, high - low)) {
        flags = spinLockIrqSave(&area->lock);
        last->nextWaiting = area->waiting;
        area->waiting = list;
        area->waitingPages += pages;
        area->waitingRanges += ranges;
        spinUnlockIrqRestore(&area->lock, flags);
        return (struct Purge){};
    }
    uint64_t given = 0;
    for (struct VmallocRange *range = list; range != nullptr; range = range->nextWaiting) {
        given += area->setup.giveBack(area->setup.context, range->use, range->owner);
    }
    flags = spinLockIrqSave(&area->lock);
    for (struct VmallocRange *range = list; range != nullptr;) {
        struct VmallocRange *next = range->nextWaiting;
        release(area, range);
        range = next;
    }
    spinUnlockIrqRestore(&area->lock, flags);
    return (struct Purge){.flushed = true, .pages = given};
}

uint64_t vmallocAreaPurge(struct VmallocArea *area) {
    return purge(area).pages;
}
