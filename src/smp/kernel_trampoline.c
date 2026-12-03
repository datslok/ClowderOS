#define LOG_PREFIX "smp: "

#include "smp/kernel_trampoline.h"

#include "arch/page.h"
#include "lib/memory.h"
#include "log/log.h"
#include "mm/layout.h"
#include "smp/trampoline.h"

// int3: a core running where no code is copied stops at once, as OpenBSD fills its trampoline (with the climb's
// empty IDT, the fault shuts the core down).
static constexpr uint8_t TRAP_BYTE = 0xcc;

static struct TrampolinePages pages;
static uint64_t tableRoot;

static void *reached(uint64_t physical) {
    return (void *)(DIRECT_MAP_START + physical);
}

int kernelTrampolineStart(const struct KernelTrampolineSetup *setup) {
    const struct BootInfo *info = setup->info;
    int error = trampolinePickPages(info->memoryRegions, info->memoryRegionCount, &pages);
    if (error != 0) {
        logError("No memory below 1 MiB for the real-mode trampoline");
        return error;
    }
    error = trampolineBuildTable(setup->lowTables, &pages, &tableRoot);
    if (error != 0) {
        logError("no page table for the trampoline (error %d)", error);
        return error;
    }
    trampolineCopyKernelHalf(setup->lowTables, tableRoot, setup->kernelPageTable);
    memset(reached(pages.code), TRAP_BYTE, PAGE_SIZE);
    memset(reached(pages.data), 0, PAGE_SIZE);
    setup->writeProtect(DIRECT_MAP_START + pages.code, PAGE_SIZE, "the trampoline's code");
    logInfo("trampoline: code at %#llx (STARTUP vector %#x), data at %#llx, page table at %#llx",
            (unsigned long long)pages.code, trampolineVector(&pages), (unsigned long long)pages.data,
            (unsigned long long)tableRoot);
    return 0;
}
