#include "mm/slab.h"

#include "lib/memory.h"

static constexpr uint32_t CLASS_SIZES[SLAB_CLASSES] = {8, 16, 32, 64, 96, 128, 192, 256, 512, 1024, 2048, 4096, 8192};
static constexpr size_t SMALL_CLASS_LARGEST = 192;
static constexpr unsigned FIRST_POWER_CLASS = 7; // 256 B, the class of 2^8
static constexpr unsigned SLOTS_IN_RECORD = 64;  // bits of a record's usedSlots
static constexpr unsigned BITS_PER_WORD = 64;

// Linux's size_index: the class of each size up to 192 B by (size - 1) / 8, so 96 and 192 need no search. A table,
// not a loop over the classes, as kmalloc is the hottest path there is.
static constexpr uint8_t SMALL_CLASS[SMALL_CLASS_LARGEST / 8] = {0, 1, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4,
                                                                 5, 5, 5, 5, 6, 6, 6, 6, 6, 6, 6, 6};

static unsigned classOf(size_t size) {
    if (size <= SMALL_CLASS_LARGEST) {
        return SMALL_CLASS[(size - 1) / 8];
    }
    unsigned bits = 64 - (unsigned)__builtin_clzll(size - 1);
    return bits - 8 + FIRST_POWER_CLASS;
}

// The highest set bit's position, from 1; 0 for 0 (Linux's fls).
static unsigned fls(unsigned value) {
    return value == 0 ? 0 : 32 - (unsigned)__builtin_clz(value);
}

static uint64_t slabBytes(const struct SlabCache *cache) {
    return PAGE_SIZE << cache->order;
}

static uint32_t bitWords(uint32_t slots) {
    return (slots + BITS_PER_WORD - 1) / BITS_PER_WORD;
}

// Slots a slab of bytes holds: past 64, their bits take the slab's last words.
static uint32_t slotsFor(uint64_t bytes, uint32_t size) {
    uint32_t slots = (uint32_t)(bytes / size);
    while (slots > SLOTS_IN_RECORD && (uint64_t)slots * size + bitWords(slots) * sizeof(uint64_t) > bytes) {
        slots--;
    }
    return slots;
}

// Linux's calculate_order: the smallest order with room for 4 × (fls(cores) + 1) slots, else 8 pages, the most. Its
// second rule, at most a sixteenth wasted, never changes a kmalloc class's order (tested); caches of other sizes bring
// it back.
static uint8_t orderFor(uint32_t size, unsigned cores) {
    uint64_t wanted = 4 * (fls(cores) + 1);
    uint8_t order = 0;
    while (order < SLAB_MAX_ORDER && (PAGE_SIZE << order) < wanted * size) {
        order++;
    }
    return order;
}

void slabInit(struct Slab *slab, const struct SlabSetup *setup) {
    *slab = (struct Slab){.setup = *setup};
    for (unsigned index = 0; index < SLAB_CLASSES; index++) {
        uint32_t size = CLASS_SIZES[index];
        uint8_t order = orderFor(size, setup->cores);
        slab->caches[index] = (struct SlabCache){
            .size = size,
            .order = order,
            .slots = slotsFor(PAGE_SIZE << order, size),
            .linkOffset = size / 2 & ~(uint32_t)(sizeof(void *) - 1),
        };
    }
}

// Which slots are handed out: in the first record for at most 64, else in the slab's last words.
static uint64_t *usedBits(const struct SlabCache *cache, struct Page *head) {
    if (cache->slots <= SLOTS_IN_RECORD) {
        return &head->usedSlots;
    }
    return (uint64_t *)(head->start + slabBytes(cache) - bitWords(cache->slots) * sizeof(uint64_t));
}

static void **linkOf(const struct SlabCache *cache, unsigned char *slot) {
    return (void **)(slot + cache->linkOffset);
}

static void addPartial(struct SlabCache *cache, struct Page *head) {
    head->previous = nullptr;
    head->next = cache->partial;
    if (cache->partial != nullptr) {
        cache->partial->previous = head;
    }
    cache->partial = head;
}

static void removePartial(struct SlabCache *cache, struct Page *head) {
    if (head->previous != nullptr) {
        head->previous->next = head->next;
    } else {
        cache->partial = head->next;
    }
    if (head->next != nullptr) {
        head->next->previous = head->previous;
    }
}

// A new slab from the buddy, every slot free and linked in address order, on the cache's list.
static bool grow(struct Slab *slab, struct SlabCache *cache) {
    uint64_t physical = 0;
    if (buddyAllocate(slab->setup.buddy, cache->order, 0, &physical) != 0) {
        return false;
    }
    struct Page *head = buddyPage(slab->setup.buddy, physical);
    unsigned char *start = slab->setup.reach(slab->setup.context, physical);
    head->owner = PAGE_OWNER_SLAB;
    head->cache = cache;
    head->start = start;
    head->slotsUsed = 0;
    head->usedSlots = 0;
    if (cache->slots > SLOTS_IN_RECORD) {
        memset(usedBits(cache, head), 0, bitWords(cache->slots) * sizeof(uint64_t));
    }
    for (uint32_t index = 0; index < cache->slots; index++) {
        unsigned char *slot = start + (uint64_t)index * cache->size;
        *linkOf(cache, slot) = index + 1 < cache->slots ? slot + cache->size : nullptr;
    }
    head->freeSlot = start;
    addPartial(cache, head);
    cache->slabs++;
    return true;
}

// Past the largest class: a block of the buddy's, as Linux's kmalloc_large. Past KMALLOC_MAX_SIZE the order is past
// 10, which the buddy refuses.
static void *allocateLarge(struct Slab *slab, size_t size, gfp_t flags) {
    unsigned order = 64 - (unsigned)__builtin_clzll((size - 1) / PAGE_SIZE);
    uint64_t physical = 0;
    if (buddyAllocate(slab->setup.buddy, order, flags & __GFP_ZERO ? BUDDY_ZERO : 0, &physical) != 0) {
        return nullptr;
    }
    buddyPage(slab->setup.buddy, physical)->owner = PAGE_OWNER_KMALLOC;
    slab->largePages += 1ull << order;
    return slab->setup.reach(slab->setup.context, physical);
}

void *slabAllocate(struct Slab *slab, size_t size, gfp_t flags) {
    if ((flags & ~__GFP_ZERO) != 0) {
        return nullptr;
    }
    if (size == 0) {
        return ZERO_SIZE_PTR;
    }
    if (size > SLAB_LARGEST_CLASS) {
        return allocateLarge(slab, size, flags);
    }
    struct SlabCache *cache = &slab->caches[classOf(size)];
    if (cache->partial == nullptr && !grow(slab, cache)) {
        return nullptr;
    }
    struct Page *head = cache->partial;
    unsigned char *slot = head->freeSlot;
    head->freeSlot = *linkOf(cache, slot);
    if (head->freeSlot == nullptr) {
        removePartial(cache, head);
    }
    uint32_t index = (uint32_t)((uint64_t)(slot - head->start) / cache->size);
    usedBits(cache, head)[index / BITS_PER_WORD] |= 1ull << (index % BITS_PER_WORD);
    head->slotsUsed++;
    cache->slotsUsed++;
    if (slab->setup.zeroEverything || (flags & __GFP_ZERO) != 0) {
        memset(slot, 0, cache->size);
    }
    return slot;
}

// The first record of the slab holding the page at page, nullptr for none: a slab of order k starts at a multiple of
// 2^k pages, so at most four records are read, with no mark on the slab's other pages to keep up.
static struct Page *slabHolding(const struct Buddy *buddy, uint64_t page) {
    for (unsigned order = 0; order <= SLAB_MAX_ORDER; order++) {
        uint64_t first = page & ~((1ull << order) - 1);
        struct Page *head = buddyPage(buddy, first * PAGE_SIZE);
        if (head != nullptr && head->state == PAGE_USED && head->owner == PAGE_OWNER_SLAB &&
            first + (1ull << head->order) > page) {
            return head;
        }
    }
    return nullptr;
}

static void freeLarge(struct Slab *slab, struct Page *record, uint64_t physical) {
    record->owner = PAGE_OWNER_NONE;
    slab->largePages -= 1ull << record->order;
    buddyFree(slab->setup.buddy, physical, record->order);
}

// The slot back on its slab's list; an empty slab back to the buddy.
static void freeSlot(struct Slab *slab, struct Page *head, uint64_t headPhysical, uint32_t index) {
    struct SlabCache *cache = head->cache;
    unsigned char *slot = head->start + (uint64_t)index * cache->size;
    usedBits(cache, head)[index / BITS_PER_WORD] &= ~(1ull << (index % BITS_PER_WORD));
    head->slotsUsed--;
    cache->slotsUsed--;
    if (head->slotsUsed == 0) {
        if (head->freeSlot != nullptr) {
            removePartial(cache, head);
        }
        head->owner = PAGE_OWNER_NONE;
        cache->slabs--;
        buddyFree(slab->setup.buddy, headPhysical, cache->order);
        return;
    }
    if (head->freeSlot == nullptr) {
        addPartial(cache, head);
    }
    *linkOf(cache, slot) = head->freeSlot;
    head->freeSlot = slot;
}

// Checks a free and gives it back, or says why not.
static bool freeIsGood(struct Slab *slab, const void *address, enum SlabBadFree *why) {
    uint64_t physical = 0;
    if (!slab->setup.physicalOf(slab->setup.context, address, &physical)) {
        *why = SLAB_NOT_KMALLOC;
        return false;
    }
    uint64_t page = physical / PAGE_SIZE;
    struct Page *record = buddyPage(slab->setup.buddy, physical);
    if (record != nullptr && record->state == PAGE_USED && record->owner == PAGE_OWNER_KMALLOC) {
        if (physical % PAGE_SIZE != 0) {
            *why = SLAB_NOT_A_SLOT;
            return false;
        }
        freeLarge(slab, record, physical);
        return true;
    }
    struct Page *head = slabHolding(slab->setup.buddy, page);
    if (head == nullptr) {
        *why = SLAB_NOT_KMALLOC;
        return false;
    }
    const struct SlabCache *cache = head->cache;
    uint64_t offset = (uint64_t)((const unsigned char *)address - head->start);
    uint64_t index = offset / cache->size;
    if (offset % cache->size != 0 || index >= cache->slots) {
        *why = SLAB_NOT_A_SLOT;
        return false;
    }
    if ((usedBits(cache, head)[index / BITS_PER_WORD] & 1ull << (index % BITS_PER_WORD)) == 0) {
        *why = SLAB_ALREADY_FREE;
        return false;
    }
    uint64_t headPhysical = physical - offset;
    freeSlot(slab, head, headPhysical, (uint32_t)index);
    return true;
}

void slabFree(struct Slab *slab, const void *address) {
    if (address == nullptr || address == ZERO_SIZE_PTR) {
        return;
    }
    enum SlabBadFree why = SLAB_NOT_KMALLOC;
    if (!freeIsGood(slab, address, &why)) {
        slab->setup.badFree(slab->setup.context, address, why);
    }
}

const char *slabBadFreeName(enum SlabBadFree why) {
    switch (why) {
    case SLAB_NOT_KMALLOC:
        return "not kmalloc's";
    case SLAB_NOT_A_SLOT:
        return "not at a slot's start";
    case SLAB_ALREADY_FREE:
        return "already free";
    }
    return "unknown";
}

uint64_t slabPages(const struct Slab *slab) {
    uint64_t pages = slab->largePages;
    for (unsigned index = 0; index < SLAB_CLASSES; index++) {
        pages += slab->caches[index].slabs << slab->caches[index].order;
    }
    return pages;
}

static struct Slab *kernelSlab;

void kmallocUse(struct Slab *slab) {
    kernelSlab = slab;
}

void *kmalloc(size_t size, gfp_t flags) {
    return kernelSlab != nullptr ? slabAllocate(kernelSlab, size, flags) : nullptr;
}

void *kzalloc(size_t size, gfp_t flags) {
    return kmalloc(size, flags | __GFP_ZERO);
}

void kfree(const void *address) {
    if (kernelSlab != nullptr) {
        slabFree(kernelSlab, address);
    }
}
