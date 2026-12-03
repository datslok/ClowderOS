#include "smp/trampoline.h"

#include "arch/paging.h"
#include "lib/errno.h"

static constexpr uint64_t BELOW = 1024 * 1024;
static constexpr uint64_t TRAMPOLINE_SIZE = 2 * PAGE_SIZE;
static constexpr uint64_t CR3_LIMIT = 1ull << 32;
static constexpr size_t KERNEL_HALF = PAGE_TABLE_ENTRIES / 2;

int trampolinePickPages(const struct BootMemoryRegion *regions, size_t regionCount, struct TrampolinePages *pages) {
    uint64_t best = 0;
    for (size_t index = 0; index < regionCount; index++) {
        const struct BootMemoryRegion *region = &regions[index];
        if (region->type != BOOT_MEMORY_USABLE) {
            continue;
        }
        // The pages taken end at end, so they are whole: an unaligned start needs no rounding. They start at page 0
        // only for a run of exactly two pages there, and best 0 means none: page 0 is never taken.
        uint64_t start = region->base;
        uint64_t end = (region->base + region->length) & ~(PAGE_SIZE - 1);
        end = end > BELOW ? BELOW : end;
        if (end >= start + TRAMPOLINE_SIZE && end - TRAMPOLINE_SIZE > best) {
            best = end - TRAMPOLINE_SIZE;
        }
    }
    if (best == 0) {
        return -ENOMEM;
    }
    *pages = (struct TrampolinePages){.code = best, .data = best + PAGE_SIZE};
    return 0;
}

int trampolineBuildTable(const struct PageTableMemory *memory, const struct TrampolinePages *pages, uint64_t *root) {
    uint64_t table = 0;
    int error = pageTableCreate(memory, &table);
    if (error != 0) {
        return error;
    }
    if (table >= CR3_LIMIT) {
        return -ERANGE;
    }
    error = pageTableMap(memory, table, pages->code, pages->code, PAGE_SIZE, 0, PAGE_SIZE);
    if (error == 0) {
        error = pageTableMap(memory, table, pages->data, pages->data, PAGE_SIZE, PAGE_NO_EXECUTE, PAGE_SIZE);
    }
    if (error != 0) {
        return error;
    }
    *root = table;
    return 0;
}

void trampolineCopyKernelHalf(const struct PageTableMemory *memory, uint64_t root, uint64_t kernelRoot) {
    uint64_t *entries = memory->reach(memory->context, root);
    const uint64_t *kernelEntries = memory->reach(memory->context, kernelRoot);
    for (size_t index = KERNEL_HALF; index < PAGE_TABLE_ENTRIES; index++) {
        entries[index] = kernelEntries[index];
    }
}
