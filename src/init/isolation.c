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
// The kernel's tables, for the doorway: global pages kept.
static struct PageTableMemory doorwayTables;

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

void isolationDecide(struct KernelMemory *memory) {
    const struct PtiCpu cpu = thisCpu();
    memory->isolated = ptiWanted(&kernelLog, &cpu);
}

void isolationStart(struct KernelMemory *memory) {
    if (!memory->isolated) {
        return;
    }
    doorwayTables = memory->tables;
    doorwayTables.dropped = 0;
    areas = (struct EntryAreas){
        .tables = &doorwayTables,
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

// A page from each of the kernel's mappers: the early tables' (its code, the direct map) and the buddy's (vmalloc).
static void checkNotGlobal(const struct KernelMemory *memory) {
    void *buffer = vmalloc(PAGE_SIZE);
    const void *const pages[] = {kernelCodeEnd - 1, directMapAddress(memory->pageTable), buffer};
    for (size_t index = 0; index < sizeof(pages) / sizeof(pages[0]); index++) {
        struct PageTranslation page = {};
        if (pageTableTranslate(&memory->tables, memory->pageTable, (uintptr_t)pages[index], &page) != 0 ||
            (page.flags & PAGE_GLOBAL) != 0) {
            panic("page-table isolation: the kernel's page at %p is global or not mapped", pages[index]);
        }
    }
    vfree(buffer);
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
    checkNotGlobal(memory);
    logInfo("page-table isolation: programs run on a table of their own, %llu pages of the kernel in it for %u core%s",
            (unsigned long long)doorway, areas.added, areas.added == 1 ? "" : "s");
}
