#include "init/isolation.h"

#include "arch/apic.h"
#include "arch/cpu.h"
#include "arch/paging.h"
#include "arch/sections.h"
#include "log/log.h"
#include "log/panic.h"
#include "mm/entry_area.h"
#include "mm/layout.h"
#include "mm/pti.h"
#include "random/kernel_random.h"
#include "smp/cores.h"

// Where the check maps its user page: any address a program could have.
static constexpr uint64_t CHECK_PAGE = 0x400000;

static struct EntryAreas areas;

static uint32_t pickPlace(void *, uint32_t bound) {
    return randomBelow(kernelRandom(), bound);
}

static struct PtiCpu thisCpu(void) {
    return (struct PtiCpu){
        .vendor = cpuVendorOf(cpuid(0, 0)),
        .family = cpuFamily(),
        .model = cpuModel(),
        .archCapabilities = cpuHas(CPU_ARCH_CAPABILITIES) ? cpuReadMsr(MSR_ARCH_CAPABILITIES) : 0,
    };
}

static uint64_t entryTextSize(void) {
    return (uint64_t)(entryTextEnd - entryTextStart);
}

void isolationStart(struct KernelMemory *memory) {
    const struct PtiCpu cpu = thisCpu();
    if (!ptiWanted(&kernelLog, &cpu)) {
        return;
    }
    areas = (struct EntryAreas){
        .tables = &memory->tables,
        .kernelRoot = memory->pageTable,
        .cores = smpCores.possible,
        .pick = layoutKaslrOff() ? nullptr : pickPlace,
    };
    int error = entryAreasStart(&areas);
    if (error == 0) {
        error = entryAreasShare(&areas, (uintptr_t)entryTextStart, entryTextSize(), 0);
    }
    if (error != 0) {
        panic("page-table isolation: the kernel's entry not mapped (error %d)", error);
    }
    entryAreasUse(&areas);
    memoryIsolateSpaces(memory, areas.userRoot);
}

void isolationCheck(struct KernelMemory *memory) {
    if (entryAreasKernel() == nullptr) {
        return;
    }
    struct AddressSpace *space = nullptr;
    if (addressSpaceCreate(&memory->spaces, &space) != 0 ||
        addressSpaceMapZeroed(space, CHECK_PAGE, PAGE_SIZE, PAGE_NO_EXECUTE) != 0) {
        panic("page-table isolation: no memory for the check's address space");
    }
    const struct PageTableMemory *tables = memory->spaces.tables;
    uint64_t user = pageTableMapped(tables, space->root + PAGE_SIZE, 0, USER_HALF_END);
    uint64_t kernel = pageTableMapped(tables, space->root + PAGE_SIZE, LAYOUT_SPACE_START, USER_HALF_END);
    // The entry code, the IDT, each core's: counted on its own, not from what was mapped.
    uint64_t doorway = entryTextSize() / PAGE_SIZE + 1 + areas.added * ENTRY_AREA_CORE_MAPPED;
    if (user != PAGE_SIZE || kernel != doorway * PAGE_SIZE) {
        panic("page-table isolation: a program's table maps %llu bytes of its own, %llu of the kernel, not %llu",
              (unsigned long long)user, (unsigned long long)kernel, (unsigned long long)(doorway * PAGE_SIZE));
    }
    addressSpacePut(space);
    // clang-format off: it splits adjacent string literals mid-word.
    logInfo("page-table isolation: a second table a program, %llu pages of the kernel in it for %u core%s, checked; "
            "not switched to yet",
            (unsigned long long)doorway, areas.added, areas.added == 1 ? "" : "s");
    // clang-format on
}
