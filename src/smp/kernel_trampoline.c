// Kernel glue, not built into the Windows tests: it reads the boot core's registers.
#define LOG_PREFIX "smp: "

#include "smp/kernel_trampoline.h"

#include "arch/cpu.h"
#include "arch/page.h"
#include "arch/paging.h"
#include "lib/memory.h"
#include "log/log.h"
#include "mm/layout.h"
#include "smp/trampoline.h"

// int3: the rest of the code page, so a core running past the climb stops at once, as OpenBSD fills its trampoline
// (with the climb's empty IDT, the fault shuts the core down).
static constexpr uint8_t TRAP_BYTE = 0xcc;
static constexpr uint32_t CPUID_X2APIC_LEAF = 0xb;

static struct TrampolinePages pages;
static uint64_t tableRoot;
static const struct PageTableMemory *lowTables;
static uint64_t kernelPageTable;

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
    lowTables = setup->lowTables;
    kernelPageTable = setup->kernelPageTable;
    error = trampolineBuildTable(lowTables, &pages, &tableRoot);
    if (error != 0) {
        logError("no page table for the trampoline (error %d)", error);
        return error;
    }
    memset(reached(pages.code), TRAP_BYTE, PAGE_SIZE);
    memcpy(reached(pages.code), trampolineCode, trampolineCodeSize());
    memset(reached(pages.data), 0, PAGE_SIZE);
    setup->writeProtect(DIRECT_MAP_START + pages.code, PAGE_SIZE, "the trampoline's code");
    logInfo("trampoline: code at %#llx (STARTUP vector %#x), data at %#llx, page table at %#llx",
            (unsigned long long)pages.code, trampolineVector(&pages), (unsigned long long)pages.data,
            (unsigned long long)tableRoot);
    return 0;
}

// Leaf 0xb names the x2APIC ID where its EBX is not zero (the SDM's test that the leaf is there).
static bool hasX2apicIdLeaf(void) {
    return cpuid(0, 0).eax >= CPUID_X2APIC_LEAF && cpuid(CPUID_X2APIC_LEAF, 0).ebx != 0;
}

uint8_t kernelTrampolineArm(const struct TrampolineCore *cores, uint32_t count, void (*entry)(void *argument)) {
    trampolineCopyKernelHalf(lowTables, tableRoot, kernelPageTable);
    const struct TrampolineState state = {
        .code = pages.code,
        .pageTable = (uint32_t)tableRoot,
        .cr4 = cpuReadCr4(),
        .efer = cpuReadMsr(MSR_EFER),
        .pat = PAT_LAYOUT,
        .entry = entry,
        .cores = cores,
        .coreCount = count,
        .x2apicIdLeaf = hasX2apicIdLeaf(),
    };
    trampolineFillData(reached(pages.data), &state);
    return trampolineVector(&pages);
}

uint64_t kernelTrampolinePageTable(void) {
    return kernelPageTable;
}
