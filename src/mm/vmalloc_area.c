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

// Hands out [start, end) of the free range around it: the free range shrinks, or splits around it, or, wholly used,
// moves to the busy tree as the record. Every record needed is had before anything changes.
static int carve(struct VmallocArea *area, struct VmallocRange *free, uint64_t start, uint64_t end) {
    bool atStart = start == free->start;
    bool atEnd = end == free->end;
    struct VmallocRange *busy = free;
    struct VmallocRange *after = nullptr;
    if (!atStart || !atEnd) {
        busy = area->setup.allocateRecord(area->setup.context);
        if (busy == nullptr) {
            return -ENOMEM;
        }
    }
    if (!atStart && !atEnd) {
        after = area->setup.allocateRecord(area->setup.context);
        if (after == nullptr) {
            area->setup.freeRecord(area->setup.context, busy);
            return -ENOMEM;
        }
    }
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
    return 0;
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
    uint64_t flags = spinLockIrqSave(&area->lock);
    struct VmallocRange *free = lowestFit(area, length, search, align, phase);
    int error = -ENOMEM;
    if (free != nullptr) {
        uint64_t start = free->start + offsetIn(free, align, phase);
        error = carve(area, free, start, start + length);
        *address = error == 0 ? start : *address;
    }
    spinUnlockIrqRestore(&area->lock, flags);
    return error;
}

int vmallocAreaTake(struct VmallocArea *area, uint64_t start, uint64_t size) {
    uint64_t length = lengthOf(area, size);
    uint64_t areaEnd = area->setup.start + area->setup.size;
    if (start % PAGE_SIZE != 0 || length == 0 || start < area->setup.start || start >= areaEnd ||
        length > areaEnd - start) {
        return -EINVAL;
    }
    uint64_t flags = spinLockIrqSave(&area->lock);
    struct VmallocRange *free = rangeAtOrBefore(&area->free, start);
    int error = -EBUSY;
    if (free != nullptr && free->end >= start + length) {
        error = carve(area, free, start, start + length);
    }
    spinUnlockIrqRestore(&area->lock, flags);
    return error;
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
    if (range != nullptr && range->use == use) {
        range->use = VMALLOC_USE_NONE;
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
