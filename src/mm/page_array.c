#include "mm/page_array.h"

#include "arch/paging.h"
#include "lib/errno.h"
#include "lib/memory.h"
#include "mm/direct_map.h"

static constexpr uint64_t ARRAY_FLAGS = PAGE_WRITE | PAGE_GLOBAL | PAGE_NO_EXECUTE;
static constexpr uint64_t GAP_FLAGS = PAGE_GLOBAL | PAGE_NO_EXECUTE;

// A run of RAM: its whole pages as page numbers [firstPage, endPage), and the array's bytes [from, to) holding the
// records of the 4 MiB blocks around them, widened to whole array pages.
struct Run {
    uint64_t firstPage;
    uint64_t endPage;
    uint64_t from;
    uint64_t to;
};

static uint64_t larger(uint64_t a, uint64_t b) {
    return a > b ? a : b;
}

// The next run holding a whole page: false when none is left.
static bool nextRun(const struct BootMemoryRegion *regions, size_t regionCount, size_t *index, struct Run *run) {
    uint64_t base = 0;
    uint64_t end = 0;
    while (directMapNextRun(regions, regionCount, index, &base, &end)) {
        run->firstPage = (base + PAGE_SIZE - 1) / PAGE_SIZE;
        run->endPage = end / PAGE_SIZE;
        if (run->firstPage < run->endPage) {
            uint64_t firstBlock = run->firstPage / PAGE_BLOCK_PAGES;
            uint64_t endBlock = (run->endPage + PAGE_BLOCK_PAGES - 1) / PAGE_BLOCK_PAGES;
            run->from = firstBlock * PAGE_BLOCK_PAGES * sizeof(struct Page) / PAGE_SIZE * PAGE_SIZE;
            run->to = (endBlock * PAGE_BLOCK_PAGES * sizeof(struct Page) + PAGE_SIZE - 1) / PAGE_SIZE * PAGE_SIZE;
            return true;
        }
    }
    return false;
}

// Maps the array's [from, to) at start from new memory: a 2 MiB page where a whole aligned one fits and memory gives
// one (fewer TLB entries for the array's lookups), else 4 KiB.
static int mapPieces(const struct PageTableMemory *tables, uint64_t root, const struct PageArrayMemory *memory,
                     uint64_t start, uint64_t from, uint64_t to, uint64_t *mappedBytes) {
    while (from < to) {
        uint64_t physical = 0;
        uint64_t size = PAGE_SIZE_2M;
        bool huge = from % PAGE_SIZE_2M == 0 && to - from >= PAGE_SIZE_2M &&
                    memory->allocate(memory->context, PAGE_SIZE_2M, &physical) == 0;
        if (!huge) {
            size = PAGE_SIZE;
            int error = memory->allocate(memory->context, PAGE_SIZE, &physical);
            if (error != 0) {
                return error;
            }
        }
        int error = pageTableMap(tables, root, start + from, physical, size, ARRAY_FLAGS, size);
        if (error != 0) {
            return error;
        }
        from += size;
        *mappedBytes += size;
    }
    return 0;
}

int pageArrayMap(const struct PageTableMemory *tables, uint64_t root, const struct PageArrayMemory *memory,
                 uint64_t start, const struct BootMemoryRegion *regions, size_t regionCount, uint64_t *mappedBytes) {
    *mappedBytes = 0;
    size_t index = 0;
    struct Run run = {};
    // Runs may share a block or an array page: the one before mapped it.
    uint64_t mappedEnd = 0;
    // The gaps' zeroed page, taken at the first gap.
    uint64_t zeroPage = 0;
    while (nextRun(regions, regionCount, &index, &run)) {
        if (run.endPage > DIRECT_MAP_SIZE / PAGE_SIZE) {
            return -ERANGE;
        }
        if (run.from > mappedEnd) {
            int error = zeroPage != 0 ? 0 : tables->allocate(tables->context, &zeroPage);
            if (error == 0) {
                error =
                    pageTableMapRepeated(tables, root, start + mappedEnd, run.from - mappedEnd, zeroPage, GAP_FLAGS);
            }
            if (error != 0) {
                return error;
            }
        }
        int error = mapPieces(tables, root, memory, start, larger(run.from, mappedEnd), run.to, mappedBytes);
        if (error != 0) {
            return error;
        }
        mappedEnd = larger(mappedEnd, run.to);
    }
    return 0;
}

uint64_t pageArrayInit(struct Page *pages, const struct BootMemoryRegion *regions, size_t regionCount) {
    uint64_t ramPages = 0;
    size_t index = 0;
    struct Run run = {};
    // Cleared up to here: a run sharing a block or an array page with the one before keeps that one's records.
    uint64_t clearedEnd = 0;
    while (nextRun(regions, regionCount, &index, &run)) {
        uint64_t from = larger(run.from, clearedEnd);
        if (from < run.to) {
            // Zero is PAGE_ABSENT: the holes' records in these blocks.
            memset((char *)pages + from, 0, run.to - from);
        }
        clearedEnd = larger(clearedEnd, run.to);
        for (uint64_t page = run.firstPage; page < run.endPage; page++) {
            pages[page].state = PAGE_RESERVED;
        }
        ramPages += run.endPage - run.firstPage;
    }
    return ramPages;
}

uint64_t pageArrayRecords(const struct BootMemoryRegion *regions, size_t regionCount) {
    uint64_t records = 0;
    size_t index = 0;
    struct Run run = {};
    while (nextRun(regions, regionCount, &index, &run)) {
        records = (run.endPage + PAGE_BLOCK_PAGES - 1) / PAGE_BLOCK_PAGES * PAGE_BLOCK_PAGES;
    }
    return records;
}
