#include "mm/memory_stress.h"

#include "lib/errno.h"
#include "lib/memory.h"
#include "lib/pattern.h"
#include "mm/slab.h"
#include "mm/vmalloc.h"

// A held block's first two words: the next held block's physical address (0 ends the chain: the first 1 MiB is never
// handed out) and its key; the pattern fills the rest. Kept in the blocks, so taking all memory needs none of its own.
struct HeldBlock {
    uint64_t next;
    uint64_t key;
};

static constexpr size_t HELD_HEADER = sizeof(struct HeldBlock);

// One block in WHOLE_ONE_IN, those whose key's low bits are zero, patterned and checked whole; the rest only in each
// page's first and last words. For speed: every byte of 240 MiB twelve times took 25 s in QEMU, and the allocators'
// bugs are whole pages (one handed out twice, a wrong address, a merge missed), which a page's edges show.
static constexpr uint64_t WHOLE_ONE_IN = 64;
static constexpr size_t WORD = sizeof(uint64_t);

static void *reachPage(const struct Buddy *buddy, uint64_t physical) {
    return buddy->setup.reach(buddy->setup.context, physical);
}

static bool patternedWhole(uint64_t key) {
    return key % WHOLE_ONE_IN == 0;
}

// The pieces of a block patterned: the whole after the header, or each page's first word (the first page's after the
// header) and last word. Piece index of count; its offset and size.
static size_t pieceCount(unsigned order, uint64_t key) {
    return patternedWhole(key) ? 1 : 2ull << order;
}

static void piece(unsigned order, uint64_t key, size_t index, size_t *offset, size_t *size) {
    if (patternedWhole(key)) {
        *offset = HELD_HEADER;
        *size = (PAGE_SIZE << order) - HELD_HEADER;
        return;
    }
    size_t page = (size_t)(index / 2) * PAGE_SIZE;
    *offset = index % 2 == 1 ? page + PAGE_SIZE - WORD : page == 0 ? HELD_HEADER : page;
    *size = WORD;
}

// The offset of the first byte of the block's pieces not as expected (zero, or the pattern), or PATTERN_INTACT.
static size_t checkPieces(const unsigned char *bytes, uint64_t physical, unsigned order, uint64_t key, bool zero) {
    for (size_t index = 0; index < pieceCount(order, key); index++) {
        size_t offset = 0;
        size_t size = 0;
        piece(order, key, index, &offset, &size);
        size_t wrong =
            zero ? patternCheckZero(bytes + offset, size) : patternCheck(bytes + offset, size, physical + offset, key);
        if (wrong != PATTERN_INTACT) {
            return offset + wrong;
        }
    }
    return PATTERN_INTACT;
}

static void fillPieces(unsigned char *bytes, uint64_t physical, unsigned order, uint64_t key) {
    for (size_t index = 0; index < pieceCount(order, key); index++) {
        size_t offset = 0;
        size_t size = 0;
        piece(order, key, index, &offset, &size);
        patternFill(bytes + offset, size, physical + offset, key);
    }
}

static int blockProblem(struct MemoryStressPages *result, const char *problem, uint64_t physical, unsigned order,
                        size_t offset) {
    result->problem = problem;
    result->physical = physical;
    result->order = order;
    result->offset = offset;
    return -EIO;
}

// Whether a block of order or above is still on the lists, which the buddy's -ENOMEM said there was not.
static bool blockLeft(const struct Buddy *buddy, unsigned order) {
    for (unsigned listOrder = order; listOrder <= PAGE_MAX_ORDER; listOrder++) {
        for (unsigned pool = 0; pool < BUDDY_POOLS; pool++) {
            if (buddyFreeBlocks(buddy, pool, listOrder) != 0) {
                return true;
            }
        }
    }
    return false;
}

// Takes blocks of order until none is left, each checked zeroed when the buddy zeroes everything, then patterned and
// chained: the chain's first block, 0 for none.
static int takeEvery(struct Buddy *buddy, unsigned order, struct Random *random, struct MemoryStressRound *round,
                     uint64_t *chain, struct MemoryStressPages *result) {
    uint64_t physical = 0;
    while (buddyAllocate(buddy, order, 0, &physical) == 0) {
        unsigned char *bytes = reachPage(buddy, physical);
        struct HeldBlock held = {.next = *chain, .key = randomU64(random)};
        size_t offset =
            buddy->setup.zeroEverything ? checkPieces(bytes, physical, order, held.key, true) : PATTERN_INTACT;
        if (offset != PATTERN_INTACT) {
            return blockProblem(result, "not zeroed", physical, order, offset);
        }
        memcpy(bytes, &held, HELD_HEADER);
        fillPieces(bytes, physical, order, held.key);
        *chain = physical;
        round->blocks++;
    }
    if (blockLeft(buddy, order)) {
        return blockProblem(result, "a block left on the lists when the buddy said none was", 0, order, 0);
    }
    return 0;
}

// Checks every block of the chain and gives it back.
static int giveBack(struct Buddy *buddy, unsigned order, uint64_t chain, struct MemoryStressPages *result) {
    while (chain != 0) {
        uint64_t physical = chain;
        const unsigned char *bytes = reachPage(buddy, physical);
        struct HeldBlock held;
        memcpy(&held, bytes, HELD_HEADER);
        size_t offset = checkPieces(bytes, physical, order, held.key, false);
        if (offset != PATTERN_INTACT) {
            return blockProblem(result, "changed while held", physical, order, offset);
        }
        chain = held.next;
        buddyFree(buddy, physical, order);
    }
    return 0;
}

int memoryStressPages(struct Buddy *buddy, struct Random *random, struct MemoryStressPages *result) {
    *result = (struct MemoryStressPages){.freeBefore = buddyFreePages(buddy)};
    for (unsigned index = 0; index < MEMORY_STRESS_ROUNDS; index++) {
        unsigned order = index <= PAGE_MAX_ORDER ? PAGE_MAX_ORDER - index : PAGE_MAX_ORDER;
        struct MemoryStressRound round = {.order = order};
        uint64_t chain = 0;
        int error = takeEvery(buddy, order, random, &round, &chain, result);
        if (error == 0) {
            error = giveBack(buddy, order, chain, result);
        }
        if (error != 0) {
            return error;
        }
        result->rounds[index] = round;
    }
    result->freeAfter = buddyFreePages(buddy);
    // The reclaimers may give pages back while memory runs out, never take any.
    if (result->freeAfter < result->freeBefore) {
        return blockProblem(result, "fewer pages free after than before", 0, 0, 0);
    }
    if (result->rounds[MEMORY_STRESS_ROUNDS - 1].blocks < result->rounds[0].blocks) {
        return blockProblem(result, "fewer blocks of order 10 in the last round than the first", 0, PAGE_MAX_ORDER, 0);
    }
    return 0;
}

// The heap round's live blocks, at most HEAP_LIVE at once: enough for slabs to fill and empty, and for vmalloc's
// ranges to fragment the area. Static, 16 KiB, as the round must not use the heap it tests to keep its list.
static constexpr unsigned HEAP_LIVE = 512;

struct HeapBlock {
    void *address;
    size_t size;
    uint64_t key;
    bool vmalloced;
};

static struct HeapBlock heapBlocks[HEAP_LIVE];
static unsigned heapCount;

// kmalloc's sizes mostly small, each power of two up to 8 KiB as likely, one in 32 up to 64 KiB, past the slab to the
// buddy; vmalloc's mostly up to 64 pages, one in 16 up to 5 MiB, so 2 MiB pages are used too.
static size_t kmallocSize(struct Random *random) {
    uint32_t limit = randomBelow(random, 32) == 0 ? 64 * 1024 : 1u << (1 + randomBelow(random, 13));
    return 1 + randomBelow(random, limit);
}

static size_t vmallocSize(struct Random *random) {
    uint32_t limit = randomBelow(random, 16) == 0 ? 5 * 1024 * 1024 : 64 * PAGE_SIZE;
    return 1 + randomBelow(random, limit);
}

static void heapTake(struct Random *random, struct MemoryStressHeap *result) {
    bool vmalloced = randomBelow(random, 8) == 0;
    size_t size = vmalloced ? vmallocSize(random) : kmallocSize(random);
    void *address = vmalloced ? vmalloc(size) : kmalloc(size, GFP_KERNEL);
    if (address == nullptr) {
        return;
    }
    uint64_t key = randomU64(random);
    patternFill(address, size, (uintptr_t)address, key);
    heapBlocks[heapCount++] = (struct HeapBlock){.address = address, .size = size, .key = key, .vmalloced = vmalloced};
    if (vmalloced) {
        result->vmallocs++;
    } else {
        result->kmallocs++;
    }
}

static int heapGiveBack(unsigned index, struct MemoryStressHeap *result) {
    struct HeapBlock block = heapBlocks[index];
    size_t offset = patternCheck(block.address, block.size, (uintptr_t)block.address, block.key);
    if (offset != PATTERN_INTACT) {
        result->problem =
            block.vmalloced ? "a vmalloc buffer changed while held" : "a kmalloc block changed while held";
        result->address = block.address;
        result->size = block.size;
        result->offset = offset;
        return -EIO;
    }
    if (block.vmalloced) {
        vfree(block.address);
    } else {
        kfree(block.address);
    }
    heapBlocks[index] = heapBlocks[--heapCount];
    return 0;
}

int memoryStressHeap(struct Random *random, unsigned steps, struct MemoryStressHeap *result) {
    *result = (struct MemoryStressHeap){};
    heapCount = 0;
    int error = 0;
    for (unsigned step = 0; step < steps && error == 0; step++) {
        if (heapCount < HEAP_LIVE && (heapCount == 0 || randomBelow(random, 2) == 0)) {
            heapTake(random, result);
        } else {
            error = heapGiveBack(randomBelow(random, heapCount), result);
        }
    }
    while (heapCount != 0 && error == 0) {
        error = heapGiveBack(heapCount - 1, result);
    }
    return error;
}
