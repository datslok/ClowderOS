#include "mm/slab.h"

#include "arch/interrupt_flag.h"
#include "lib/memory.h"

static constexpr uint32_t CLASS_SIZES[SLAB_CLASSES] = {8, 16, 32, 64, 96, 128, 192, 256, 512, 1024, 2048, 4096, 8192};
static constexpr size_t SMALL_CLASS_LARGEST = 192;
static constexpr unsigned FIRST_POWER_CLASS = 7; // 256 B, the class of 2^8
static constexpr unsigned SLOTS_IN_RECORD = 64;  // bits of a record's usedSlots and listedSlots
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

// Slots a slab of bytes holds: past 64, their two bitmaps take the slab's last words.
static uint32_t slotsFor(uint64_t bytes, uint32_t size) {
    uint32_t slots = (uint32_t)(bytes / size);
    while (slots > SLOTS_IN_RECORD && (uint64_t)slots * size + 2 * bitWords(slots) * sizeof(uint64_t) > bytes) {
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

static size_t sheafBytes(uint32_t capacity) {
    return sizeof(struct SlabSheaf) + (size_t)capacity * sizeof(struct SlabEntry);
}

// Linux's calculate_sheaf_capacity by the slot's size, rounded up to fill a class. A slot keeps its slab beside it,
// 16 bytes to Linux's 8, so a request sets its bit without the four-record search.
static uint32_t sheafCapacityFor(uint32_t size) {
    uint32_t capacity = size >= PAGE_SIZE ? 4 : size >= 1024 ? 12 : size >= 256 ? 26 : 60;
    uint32_t bytes = CLASS_SIZES[classOf(sheafBytes(capacity))];
    return (uint32_t)((bytes - sizeof(struct SlabSheaf)) / sizeof(struct SlabEntry));
}

// Linux's min_partial: max(5, min(10, ilog2(size) / 2)).
static uint32_t keepEmptyFor(uint32_t size) {
    uint32_t half = (31 - (uint32_t)__builtin_clz(size)) / 2;
    if (half < SLAB_KEEP_EMPTY_LEAST) {
        return SLAB_KEEP_EMPTY_LEAST;
    }
    return half > SLAB_KEEP_EMPTY_MOST ? SLAB_KEEP_EMPTY_MOST : half;
}

static uint64_t reclaimSlab(void *context) {
    return slabDrain(context);
}

void slabInit(struct Slab *slab, const struct SlabSetup *setup) {
    *slab = (struct Slab){.setup = *setup, .reclaimer = {.reclaim = reclaimSlab, .context = slab}};
    buddyAddReclaimer(setup->buddy, &slab->reclaimer);
    for (unsigned index = 0; index < SLAB_CLASSES; index++) {
        uint32_t size = CLASS_SIZES[index];
        uint8_t order = orderFor(size, setup->cores);
        slab->caches[index] = (struct SlabCache){
            .size = size,
            .order = order,
            .slots = slotsFor(PAGE_SIZE << order, size),
            .linkOffset = size / 2 & ~(uint32_t)(sizeof(void *) - 1),
            .sheafCapacity = sheafCapacityFor(size),
            .keepEmpty = keepEmptyFor(size),
            .secret = randomU64(setup->random(setup->context)),
        };
    }
}

// A slab's two bitmaps: which slots are handed out, and which are on its free list (neither: in a magazine).
enum SlabBits { BITS_USED, BITS_LISTED };

// In the first record for at most 64 slots, else in the slab's last words, the handed-out ones first.
static uint64_t *bitsOf(const struct SlabCache *cache, struct Page *head, enum SlabBits bits) {
    if (cache->slots <= SLOTS_IN_RECORD) {
        return bits == BITS_USED ? &head->usedSlots : &head->listedSlots;
    }
    uint64_t words = bitWords(cache->slots);
    return (uint64_t *)(head->start + slabBytes(cache) - (bits == BITS_USED ? 2 : 1) * words * sizeof(uint64_t));
}

// The word holding a slot's bit of one bitmap, and the bit.
static uint64_t *bitWordOf(const struct SlabCache *cache, struct Page *head, const unsigned char *slot,
                           enum SlabBits bits, uint64_t *bit) {
    uint32_t index = (uint32_t)((uint64_t)(slot - head->start) / cache->size);
    *bit = 1ull << (index % BITS_PER_WORD);
    return &bitsOf(cache, head, bits)[index / BITS_PER_WORD];
}

static bool bitIsSet(const struct SlabCache *cache, struct Page *head, const unsigned char *slot, enum SlabBits bits) {
    uint64_t bit = 0;
    const uint64_t *word = bitWordOf(cache, head, slot, bits, &bit);
    return (*word & bit) != 0;
}

static void setBit(const struct SlabCache *cache, struct Page *head, const unsigned char *slot, enum SlabBits bits,
                   bool value) {
    uint64_t bit = 0;
    uint64_t *word = bitWordOf(cache, head, slot, bits, &bit);
    *word = value ? *word | bit : *word & ~bit;
}

// Linux's freelist_ptr_encode and decode: the next free slot's address XORed with the cache's secret and the link's
// own address, byte-swapped, so the same next slot is stored differently in every slot and the top bits, alike in
// every kernel address, land in the bottom byte.
static uintptr_t linkMask(const struct SlabCache *cache, const void *link) {
    return cache->secret ^ __builtin_bswap64((uintptr_t)link);
}

static void setLink(const struct SlabCache *cache, unsigned char *slot, const unsigned char *next) {
    uintptr_t *link = (uintptr_t *)(slot + cache->linkOffset);
    *link = (uintptr_t)next ^ linkMask(cache, link);
}

static unsigned char *getLink(const struct SlabCache *cache, unsigned char *slot) {
    const uintptr_t *link = (const uintptr_t *)(slot + cache->linkOffset);
    return (unsigned char *)(*link ^ linkMask(cache, link));
}

// Whether a link read leads where links may: nowhere, or a slot of the slab on its free list. A forged or overwritten
// one rarely does without the secret, and never to a slot handed out or in a magazine.
static bool linkIsGood(const struct SlabCache *cache, struct Page *head, const unsigned char *next) {
    if (next == nullptr) {
        return true;
    }
    uintptr_t offset = (uintptr_t)next - (uintptr_t)head->start;
    if ((uintptr_t)next < (uintptr_t)head->start || offset % cache->size != 0 || offset / cache->size >= cache->slots) {
        return false;
    }
    return bitIsSet(cache, head, next, BITS_LISTED);
}

// A cache's list of slabs, partial or empty: a slab is on one at most.
static void listAdd(struct Page **list, struct Page *head) {
    head->previous = nullptr;
    head->next = *list;
    if (*list != nullptr) {
        (*list)->previous = head;
    }
    *list = head;
}

static void listRemove(struct Page **list, struct Page *head) {
    if (head->previous != nullptr) {
        head->previous->next = head->next;
    } else {
        *list = head->next;
    }
    if (head->next != nullptr) {
        head->next->previous = head->previous;
    }
}

// Where a new slab's slot keeps its successor before the links are encoded: Sattolo's algorithm works on them.
static unsigned char **successorOf(const struct SlabCache *cache, unsigned char *start, uint32_t index) {
    return (unsigned char **)(start + (uint64_t)index * cache->size + cache->linkOffset);
}

// A new slab's free list in a random order, each of the slots! orders as likely, and no order shared with another
// slab (Linux rotates one order a cache, so one slab's order gives away every other's). Sattolo's algorithm makes a
// uniformly random cycle through the slots, in place in their links; cut at a random place it is a uniformly random
// order, as each order is one cycle cut at one place. A random number a slot, about 20 cycles each.
static void linkShuffled(struct Slab *slab, const struct SlabCache *cache, struct Page *head) {
    struct Random *random = slab->setup.random(slab->setup.context);
    unsigned char *start = head->start;
    for (uint32_t index = 0; index < cache->slots; index++) {
        *successorOf(cache, start, index) = start + (uint64_t)index * cache->size;
    }
    for (uint32_t index = cache->slots - 1; index > 0; index--) {
        unsigned char **here = successorOf(cache, start, index);
        unsigned char **there = successorOf(cache, start, randomBelow(random, index));
        unsigned char *kept = *here;
        *here = *there;
        *there = kept;
    }
    unsigned char **cut = successorOf(cache, start, randomBelow(random, cache->slots));
    head->freeSlot = *cut;
    *cut = nullptr;
    for (uint32_t index = 0; index < cache->slots; index++) {
        unsigned char *slot = start + (uint64_t)index * cache->size;
        setLink(cache, slot, *successorOf(cache, start, index));
    }
}

// A new slab from the buddy, every slot free and linked in a random order, on the cache's list. The buddy reclaims
// nothing for it: it would drain the magazine a caller is filling. slabAllocate drains and tries again instead.
static bool grow(struct Slab *slab, struct SlabCache *cache) {
    uint64_t physical = 0;
    if (buddyAllocate(slab->setup.buddy, cache->order, BUDDY_NO_RECLAIM, &physical) != 0) {
        return false;
    }
    struct Page *head = buddyPage(slab->setup.buddy, physical);
    unsigned char *start = slab->setup.reach(slab->setup.context, physical);
    head->owner = PAGE_OWNER_SLAB;
    head->cache = cache;
    head->start = start;
    head->slotsUsed = 0;
    head->usedSlots = 0;
    head->listedSlots = cache->slots == SLOTS_IN_RECORD ? ~0ull : (1ull << cache->slots) - 1;
    if (cache->slots > SLOTS_IN_RECORD) {
        size_t bytes = bitWords(cache->slots) * sizeof(uint64_t);
        memset(bitsOf(cache, head, BITS_USED), 0, bytes);
        memset(bitsOf(cache, head, BITS_LISTED), 0xff, bytes);
    }
    linkShuffled(slab, cache, head);
    listAdd(&cache->partial, head);
    cache->slabs++;
    return true;
}

// A partly used slab first, else a kept empty one, else a new one: false when memory runs out.
static bool slabReady(struct Slab *slab, struct SlabCache *cache) {
    if (cache->partial != nullptr) {
        return true;
    }
    struct Page *head = cache->emptySlabs;
    if (head == nullptr) {
        return grow(slab, cache);
    }
    listRemove(&cache->emptySlabs, head);
    cache->emptySlabCount--;
    listAdd(&cache->partial, head);
    return true;
}

// A free slot off its slab's list: false when memory runs out.
static bool slabTake(struct Slab *slab, struct SlabCache *cache, struct SlabEntry *entry) {
    if (!slabReady(slab, cache)) {
        return false;
    }
    struct Page *head = cache->partial;
    unsigned char *slot = head->freeSlot;
    unsigned char *next = getLink(cache, slot);
    if (!linkIsGood(cache, head, next)) {
        slab->setup.corruptLink(slab->setup.context, slot, next);
        next = nullptr;
    }
    setBit(cache, head, slot, BITS_LISTED, false);
    head->freeSlot = next;
    if (head->freeSlot == nullptr) {
        listRemove(&cache->partial, head);
    }
    head->slotsUsed++;
    *entry = (struct SlabEntry){.slot = slot, .head = head};
    return true;
}

static void slabRelease(struct Slab *slab, struct SlabCache *cache, struct Page *head) {
    uint64_t physical = 0;
    slab->setup.physicalOf(slab->setup.context, head->start, &physical);
    head->owner = PAGE_OWNER_NONE;
    cache->slabs--;
    buddyFree(slab->setup.buddy, physical, cache->order);
}

// A slot back on its slab's list; a slab left empty kept, past keepEmpty back to the buddy, as Linux's __slab_free.
static void slabGive(struct Slab *slab, struct SlabEntry entry) {
    struct Page *head = entry.head;
    struct SlabCache *cache = head->cache;
    if (head->freeSlot == nullptr) {
        listAdd(&cache->partial, head);
    }
    setLink(cache, entry.slot, head->freeSlot);
    setBit(cache, head, entry.slot, BITS_LISTED, true);
    head->freeSlot = entry.slot;
    if (--head->slotsUsed != 0) {
        return;
    }
    listRemove(&cache->partial, head);
    if (cache->emptySlabCount < cache->keepEmpty) {
        listAdd(&cache->emptySlabs, head);
        cache->emptySlabCount++;
        return;
    }
    slabRelease(slab, cache, head);
}

// The running core's magazines; nullptr without them.
static struct SlabMagazines *magazinesNow(const struct Slab *slab) {
    if (slab->setup.magazineCount == 0) {
        return nullptr;
    }
    return &slab->setup.magazines[slab->setup.core(slab->setup.context)];
}

// A slot's handed-out bit set or cleared, its old value returned. Atomic, outside the class's lock: two cores freeing
// slots of one slab write the same word, and of two freeing one slot at once only one finds the bit set.
static bool swapUsedBit(const struct SlabCache *cache, struct SlabEntry entry, bool value) {
    uint64_t bit = 0;
    uint64_t *word = bitWordOf(cache, entry.head, entry.slot, BITS_USED, &bit);
    uint64_t old =
        value ? __atomic_fetch_or(word, bit, __ATOMIC_RELAXED) : __atomic_fetch_and(word, ~bit, __ATOMIC_RELAXED);
    return (old & bit) != 0;
}

// The running core's count, with interrupts off so one on this core cannot interleave; one count for all without
// magazines.
static void countUsed(const struct Slab *slab, struct SlabCache *cache, int64_t change) {
    if (slab->setup.magazineCount == 0) {
        __atomic_add_fetch(&cache->slotsUsed, (uint64_t)change, __ATOMIC_RELAXED);
        return;
    }
    uint64_t flags = cpuInterruptsSave();
    magazinesNow(slab)->slotsUsed[cache - slab->caches] += change;
    cpuInterruptsRestore(flags);
}

static void markHandedOut(const struct Slab *slab, struct SlabCache *cache, struct SlabEntry entry) {
    swapUsedBit(cache, entry, true);
    countUsed(slab, cache, 1);
}

// False when the slot was free already: another core freed it first.
static bool markFree(const struct Slab *slab, struct SlabCache *cache, struct SlabEntry entry) {
    if (!swapUsedBit(cache, entry, false)) {
        return false;
    }
    countUsed(slab, cache, -1);
    return true;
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

// The handed-out slot at address, physical in a slab, or why it is not one.
static bool slotAt(const struct Slab *slab, const void *address, uint64_t physical, struct SlabEntry *entry,
                   enum SlabBadFree *why) {
    struct Page *head = slabHolding(slab->setup.buddy, physical / PAGE_SIZE);
    if (head == nullptr) {
        *why = SLAB_NOT_KMALLOC;
        return false;
    }
    const struct SlabCache *cache = head->cache;
    uint64_t offset = (uint64_t)((const unsigned char *)address - head->start);
    if (offset % cache->size != 0 || offset / cache->size >= cache->slots) {
        *why = SLAB_NOT_A_SLOT;
        return false;
    }
    *entry = (struct SlabEntry){.slot = head->start + offset, .head = head};
    if (!bitIsSet(cache, head, entry->slot, BITS_USED)) {
        *why = SLAB_ALREADY_FREE;
        return false;
    }
    return true;
}

// The class's lock, interrupts off: the flags before, for unlockClass.
static uint64_t lockClass(struct SlabCache *cache) {
    return spinLockIrqSave(&cache->lock);
}

static void unlockClass(struct SlabCache *cache, uint64_t flags) {
    spinUnlockIrqRestore(&cache->lock, flags);
}

static bool lockedSlabTake(struct Slab *slab, struct SlabCache *cache, struct SlabEntry *entry) {
    uint64_t flags = lockClass(cache);
    bool taken = slabTake(slab, cache, entry);
    unlockClass(cache, flags);
    return taken;
}

static void lockedSlabGive(struct Slab *slab, struct SlabEntry entry) {
    struct SlabCache *cache = entry.head->cache;
    uint64_t flags = lockClass(cache);
    slabGive(slab, entry);
    unlockClass(cache, flags);
}

// A new empty magazine: a slot of its class taken from the slabs straight, past every magazine, so it never asks for
// a magazine itself. No class's lock may be held: the holding class may be cache's own.
static struct SlabSheaf *sheafNew(struct Slab *slab, const struct SlabCache *cache) {
    struct SlabCache *holder = &slab->caches[classOf(sheafBytes(cache->sheafCapacity))];
    struct SlabEntry entry = {};
    if (!lockedSlabTake(slab, holder, &entry)) {
        return nullptr;
    }
    markHandedOut(slab, holder, entry);
    struct SlabSheaf *sheaf = (struct SlabSheaf *)entry.slot;
    *sheaf = (struct SlabSheaf){};
    return sheaf;
}

// A magazine of cache's slots back to their slabs.
static void sheafEmptyOut(struct Slab *slab, struct SlabCache *cache, struct SlabSheaf *sheaf) {
    uint64_t flags = lockClass(cache);
    for (uint32_t index = 0; index < sheaf->count; index++) {
        slabGive(slab, sheaf->entries[index]);
    }
    unlockClass(cache, flags);
    sheaf->count = 0;
}

// A magazine's slots back to their slabs, and the magazine to its own.
static void sheafRelease(struct Slab *slab, struct SlabCache *cache, struct SlabSheaf *sheaf) {
    if (sheaf == nullptr) {
        return;
    }
    sheafEmptyOut(slab, cache, sheaf);
    uint64_t physical = 0;
    struct SlabEntry entry = {};
    enum SlabBadFree why = SLAB_NOT_KMALLOC;
    slab->setup.physicalOf(slab->setup.context, sheaf, &physical);
    slotAt(slab, sheaf, physical, &entry, &why);
    markFree(slab, entry.head->cache, entry);
    lockedSlabGive(slab, entry);
}

static void storePut(struct SlabSheaf **list, uint32_t *count, struct SlabSheaf *sheaf) {
    sheaf->next = *list;
    *list = sheaf;
    (*count)++;
}

static struct SlabSheaf *storeTake(struct SlabSheaf **list, uint32_t *count) {
    struct SlabSheaf *sheaf = *list;
    if (sheaf != nullptr) {
        *list = sheaf->next;
        (*count)--;
    }
    return sheaf;
}

// An empty magazine, from the store or new; nullptr when memory runs out.
static struct SlabSheaf *sheafEmpty(struct Slab *slab, struct SlabCache *cache) {
    uint64_t flags = lockClass(cache);
    struct SlabSheaf *sheaf = storeTake(&cache->emptySheaves, &cache->emptyCount);
    unlockClass(cache, flags);
    return sheaf != nullptr ? sheaf : sheafNew(slab, cache);
}

static void swapSheaves(struct SlabSheaf **first, struct SlabSheaf **second) {
    struct SlabSheaf *kept = *first;
    *first = *second;
    *second = kept;
}

// A full magazine from the store in place of *current, which goes to the store's empty ones: false when the store has
// none full.
static bool tradeForFull(struct SlabCache *cache, struct SlabSheaf **current) {
    uint64_t flags = lockClass(cache);
    struct SlabSheaf *full = storeTake(&cache->fullSheaves, &cache->fullCount);
    if (full != nullptr) {
        if (*current != nullptr) {
            storePut(&cache->emptySheaves, &cache->emptyCount, *current);
        }
        *current = full;
    }
    unlockClass(cache, flags);
    return full != nullptr;
}

// An empty magazine from the store in place of *current, full, which goes to the store: false when the store has
// room for no more full ones or no empty one.
static bool tradeForEmpty(struct SlabCache *cache, struct SlabSheaf **current) {
    uint64_t flags = lockClass(cache);
    struct SlabSheaf *empty = nullptr;
    if (cache->fullCount < SLAB_STORE_FULL) {
        empty = storeTake(&cache->emptySheaves, &cache->emptyCount);
    }
    if (empty != nullptr) {
        storePut(&cache->fullSheaves, &cache->fullCount, *current);
        *current = empty;
    }
    unlockClass(cache, flags);
    return empty != nullptr;
}

// A magazine filled from the slabs, all it holds, under one hold of the lock: false when it stays empty.
static bool refill(struct Slab *slab, struct SlabCache *cache, struct SlabSheaf *sheaf) {
    uint64_t flags = lockClass(cache);
    while (sheaf->count < cache->sheafCapacity && slabTake(slab, cache, &sheaf->entries[sheaf->count])) {
        sheaf->count++;
    }
    unlockClass(cache, flags);
    return sheaf->count != 0;
}

// A free slot from the core's main magazine, Linux's alloc_from_pcs. An empty main swaps with a spare holding slots,
// else trades itself for a full one in the store, else fills from the slabs, all it holds, as Linux's refill_sheaf.
// With no magazine to be had, a slot from the slabs straight. False when memory runs out. Interrupts are off.
static bool magazineTake(struct Slab *slab, struct SlabCache *cache, struct SlabMagazines *core, unsigned class,
                         struct SlabEntry *entry) {
    struct SlabSheaf **current = &core->main[class];
    struct SlabSheaf **spare = &core->spare[class];
    if (*current == nullptr || (*current)->count == 0) {
        if (*spare != nullptr && (*spare)->count != 0) {
            swapSheaves(current, spare);
        } else if (!tradeForFull(cache, current)) {
            if (*current == nullptr) {
                swapSheaves(current, spare);
            }
            if (*current == nullptr && (*current = sheafEmpty(slab, cache)) == nullptr) {
                return lockedSlabTake(slab, cache, entry);
            }
            if (!refill(slab, cache, *current)) {
                return false;
            }
        }
    }
    *entry = (*current)->entries[--(*current)->count];
    return true;
}

// A freed slot onto the core's main magazine, Linux's free_to_pcs. A full main swaps with a spare with room, else
// becomes the spare, else goes to the store for an empty one; with the store full, the spare's slots go back to their
// slabs and it swaps in. False when no magazine can be had: the slot goes to its slab. Interrupts are off. Cores
// finding room in the store at once may each put one in: the store holds at most a core's worth past its 10, as
// Linux's barn_put_full_sheaf does not look either.
static bool magazineGive(struct Slab *slab, struct SlabCache *cache, struct SlabMagazines *core, unsigned class,
                         struct SlabEntry entry) {
    struct SlabSheaf **current = &core->main[class];
    struct SlabSheaf **spare = &core->spare[class];
    uint32_t capacity = cache->sheafCapacity;
    if (*current == nullptr || (*current)->count == capacity) {
        if (*spare != nullptr && (*spare)->count < capacity) {
            swapSheaves(current, spare);
        } else if (*current == nullptr) {
            if ((*current = sheafEmpty(slab, cache)) == nullptr) {
                return false;
            }
        } else if (*spare == nullptr) {
            struct SlabSheaf *empty = sheafEmpty(slab, cache);
            if (empty == nullptr) {
                return false;
            }
            *spare = *current;
            *current = empty;
        } else if (!tradeForEmpty(cache, current)) {
            if (__atomic_load_n(&cache->fullCount, __ATOMIC_RELAXED) < SLAB_STORE_FULL) {
                struct SlabSheaf *empty = sheafNew(slab, cache);
                if (empty == nullptr) {
                    return false;
                }
                uint64_t flags = lockClass(cache);
                storePut(&cache->fullSheaves, &cache->fullCount, *current);
                unlockClass(cache, flags);
                *current = empty;
            } else {
                sheafEmptyOut(slab, cache, *spare);
                swapSheaves(current, spare);
            }
        }
    }
    (*current)->entries[(*current)->count++] = entry;
    return true;
}

// A free slot of cache's, through the core's magazine when there are magazines, with interrupts off so an interrupt
// on this core cannot use them halfway through.
static bool take(struct Slab *slab, struct SlabCache *cache, struct SlabEntry *entry) {
    if (slab->setup.magazineCount == 0) {
        return lockedSlabTake(slab, cache, entry);
    }
    uint64_t flags = cpuInterruptsSave();
    bool taken = magazineTake(slab, cache, magazinesNow(slab), (unsigned)(cache - slab->caches), entry);
    cpuInterruptsRestore(flags);
    return taken;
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
    __atomic_add_fetch(&slab->largePages, 1ull << order, __ATOMIC_RELAXED);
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
    struct SlabEntry entry = {};
    if (!take(slab, cache, &entry)) {
        slabDrain(slab);
        if (!take(slab, cache, &entry)) {
            return nullptr;
        }
    }
    markHandedOut(slab, cache, entry);
    if (slab->setup.zeroEverything || (flags & __GFP_ZERO) != 0) {
        memset(entry.slot, 0, cache->size);
    }
    return entry.slot;
}

static void freeLarge(struct Slab *slab, struct Page *record, uint64_t physical) {
    record->owner = PAGE_OWNER_NONE;
    __atomic_sub_fetch(&slab->largePages, 1ull << record->order, __ATOMIC_RELAXED);
    buddyFree(slab->setup.buddy, physical, record->order);
}

// Checks a free and gives it back, or says why not.
static bool freeIsGood(struct Slab *slab, const void *address, enum SlabBadFree *why) {
    uint64_t physical = 0;
    if (!slab->setup.physicalOf(slab->setup.context, address, &physical)) {
        *why = SLAB_NOT_KMALLOC;
        return false;
    }
    struct Page *record = buddyPage(slab->setup.buddy, physical);
    if (record != nullptr && record->state == PAGE_USED && record->owner == PAGE_OWNER_KMALLOC) {
        if (physical % PAGE_SIZE != 0) {
            *why = SLAB_NOT_A_SLOT;
            return false;
        }
        freeLarge(slab, record, physical);
        return true;
    }
    struct SlabEntry entry = {};
    if (!slotAt(slab, address, physical, &entry, why)) {
        return false;
    }
    struct SlabCache *cache = entry.head->cache;
    if (!markFree(slab, cache, entry)) {
        *why = SLAB_ALREADY_FREE;
        return false;
    }
    if (slab->setup.magazineCount == 0) {
        lockedSlabGive(slab, entry);
        return true;
    }
    uint64_t flags = cpuInterruptsSave();
    bool given = magazineGive(slab, cache, magazinesNow(slab), (unsigned)(cache - slab->caches), entry);
    cpuInterruptsRestore(flags);
    if (!given) {
        lockedSlabGive(slab, entry);
    }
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

// Each store's magazine taken under the lock, then released without it, as releasing takes other classes' locks.
static void storeDrain(struct Slab *slab, struct SlabCache *cache, struct SlabSheaf **list, uint32_t *count) {
    for (;;) {
        uint64_t flags = lockClass(cache);
        struct SlabSheaf *sheaf = storeTake(list, count);
        unlockClass(cache, flags);
        if (sheaf == nullptr) {
            return;
        }
        sheafRelease(slab, cache, sheaf);
    }
}

// Interrupts off, so an interrupt on this core cannot use its magazines halfway through.
void slabDrainThisCore(struct Slab *slab) {
    if (slab->setup.magazineCount == 0) {
        return;
    }
    uint64_t flags = cpuInterruptsSave();
    struct SlabMagazines *magazines = magazinesNow(slab);
    for (unsigned class = 0; class < SLAB_CLASSES; class++) {
        sheafRelease(slab, &slab->caches[class], magazines->main[class]);
        sheafRelease(slab, &slab->caches[class], magazines->spare[class]);
        magazines->main[class] = nullptr;
        magazines->spare[class] = nullptr;
    }
    cpuInterruptsRestore(flags);
}

// Every core's own first, as their slots leave slabs empty for the last step.
uint64_t slabDrain(struct Slab *slab) {
    uint64_t pagesBefore = slabPages(slab);
    slabDrainThisCore(slab);
    if (slab->setup.drainOthers != nullptr && slab->setup.magazineCount != 0) {
        slab->setup.drainOthers(slab->setup.context);
    }
    for (unsigned class = 0; class < SLAB_CLASSES; class++) {
        struct SlabCache *cache = &slab->caches[class];
        storeDrain(slab, cache, &cache->fullSheaves, &cache->fullCount);
        storeDrain(slab, cache, &cache->emptySheaves, &cache->emptyCount);
    }
    // Last, as a magazine freed above can leave its own class's slab empty.
    for (unsigned class = 0; class < SLAB_CLASSES; class++) {
        struct SlabCache *cache = &slab->caches[class];
        uint64_t flags = lockClass(cache);
        while (cache->emptySlabs != nullptr) {
            struct Page *head = cache->emptySlabs;
            listRemove(&cache->emptySlabs, head);
            cache->emptySlabCount--;
            slabRelease(slab, cache, head);
        }
        unlockClass(cache, flags);
    }
    return pagesBefore - slabPages(slab);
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

static uint64_t slotsIn(const struct SlabSheaf *sheaf) {
    return sheaf != nullptr ? sheaf->count : 0;
}

// Other cores' magazines read as they change: a count, for statistics, not exact while they run.
uint64_t slabCachedSlots(struct Slab *slab) {
    uint64_t slots = 0;
    for (unsigned class = 0; class < SLAB_CLASSES; class++) {
        for (unsigned core = 0; core < slab->setup.magazineCount; core++) {
            const struct SlabMagazines *magazines = &slab->setup.magazines[core];
            slots += slotsIn(magazines->main[class]) + slotsIn(magazines->spare[class]);
        }
        struct SlabCache *cache = &slab->caches[class];
        uint64_t flags = lockClass(cache);
        for (const struct SlabSheaf *sheaf = cache->fullSheaves; sheaf != nullptr; sheaf = sheaf->next) {
            slots += sheaf->count;
        }
        unlockClass(cache, flags);
    }
    return slots;
}

int64_t slabSlotsUsed(const struct Slab *slab, unsigned class) {
    int64_t used = (int64_t)slab->caches[class].slotsUsed;
    for (unsigned core = 0; core < slab->setup.magazineCount; core++) {
        used += slab->setup.magazines[core].slotsUsed[class];
    }
    return used;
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
