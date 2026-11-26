#include "mm/memory_stats.h"

#include "lib/format.h"

static constexpr uint64_t BYTES_PER_KIB = 1024;

// Linux's zone_names for our pools.
static const char *const POOL_NAMES[BUDDY_POOLS] = {
    [BUDDY_POOL_HIGH] = "Normal",
    [BUDDY_POOL_LOW] = "DMA32",
};

static unsigned long long pagesInKib(uint64_t pages) {
    return pages * (PAGE_SIZE / BYTES_PER_KIB);
}

static unsigned long long bytesInKib(uint64_t bytes) {
    return bytes / BYTES_PER_KIB;
}

// Formats after the length text already needs: what fits is written, the new length returned, as formatText.
[[gnu::format(printf, 4, 5)]] static size_t append(char *text, size_t size, size_t length, const char *format, ...) {
    size_t at = length < size ? length : size;
    va_list arguments;
    va_start(arguments, format);
    length += formatTextList(text + at, size - at, format, arguments);
    va_end(arguments);
    return length;
}

// The pages on pool's lists.
static uint64_t listedPages(const struct Buddy *buddy, enum BuddyPool pool) {
    uint64_t pages = 0;
    for (unsigned order = 0; order <= PAGE_MAX_ORDER; order++) {
        pages += buddyFreeBlocks(buddy, pool, order) << order;
    }
    return pages;
}

size_t memoryStatsBootLine(const struct Buddy *buddy, uint64_t ramPages, const struct MemoryImageSizes *image,
                           char *text, size_t size) {
    uint64_t freePages = 0;
    uint64_t managed = 0;
    for (unsigned pool = 0; pool < BUDDY_POOLS; pool++) {
        freePages += listedPages(buddy, pool);
        managed += buddyManagedPages(buddy, pool);
    }
    size_t length =
        append(text, size, 0, "Memory: %lluK/%lluK available (", pagesInKib(freePages), pagesInKib(ramPages));
    length = append(text, size, length, "%lluK kernel code, %lluK rwdata, %lluK rodata, ", bytesInKib(image->code),
                    bytesInKib(image->rwdata), bytesInKib(image->rodata));
    return append(text, size, length, "%lluK init, %lluK bss, %lluK reserved, %lluK cma-reserved)",
                  bytesInKib(image->init), bytesInKib(image->bss), pagesInKib(ramPages - managed), 0ull);
}

size_t memoryStatsBuddyInfo(const struct Buddy *buddy, enum BuddyPool pool, char *text, size_t size) {
    size_t length = append(text, size, 0, "Node 0, zone %8s ", POOL_NAMES[pool]);
    for (unsigned order = 0; order <= PAGE_MAX_ORDER; order++) {
        length = append(text, size, length, "%6llu ", (unsigned long long)buddyFreeBlocks(buddy, pool, order));
    }
    return length;
}
