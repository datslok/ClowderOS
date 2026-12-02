// Kernel glue, not built into the Windows tests: it runs on the released cores themselves.
#define LOG_PREFIX "smp: "

#include "smp/release.h"

#include "arch/cpu.h"
#include "arch/gdt.h"
#include "arch/page.h"
#include "arch/paging.h"
#include "arch/per_core.h"
#include "irq/exceptions.h"
#include "lib/errno.h"
#include "log/log.h"
#include "log/panic.h"
#include "mm/layout.h"
#include "mm/slab.h"
#include "mm/vmalloc.h"
#include "smp/cores.h"
#include "smp/start.h"

#include <stddef.h>

// Linux's wait for a core to come up (cpuhp_wait_for_sync_state): 10 s, then it is given up.
static constexpr uint64_t ARRIVAL_TIMEOUT_NS = 10'000'000'000;

// What a core needs before it can read kernel memory: in the kernel's image, which the loader's tables map too.
static uint64_t kernelPageTable;
static uint64_t kernelCr4;

// A core's GDT and TSS, in its own per-core copy, as Linux's gdt_page and cpu_tss_rw.
PER_CORE static struct CpuTables coreTables;

static_assert(offsetof(struct SmpCoreStart, stackTop) == 0);

// On the core's own stack and the kernel's tables: the boot core's protections, its own GDT, TSS and GS, the one
// interrupt table; then it says it arrived and waits for go. The core's systems start in the roadmap's next stage.
[[noreturn]] static void coreArrive(void *argument) {
    struct SmpCoreStart *start = argument;
    cpuWriteCr0(cpuReadCr0() | CR0_WRITE_PROTECT);
    cpuWriteCr4(cpuReadCr4() | kernelCr4);
    cpuTablesLoad(start->tables);
    perCoreUse(start->perCoreOffset);
    exceptionsStartCore(start->tables);
    exceptionsWatchStack("TASK", start->stackBottom, start->stackTop);
    __atomic_store_n(&start->seenNumber, thisCoreNumber(), __ATOMIC_RELAXED);
    __atomic_store_n(&start->arrived, 1, __ATOMIC_RELEASE);
    while (__atomic_load_n(&start->go, __ATOMIC_ACQUIRE) == 0) {
        cpuRelax();
    }
    cpuHaltForever();
}

// Where the loader sends the core, on its stack and tables: no-execute and Linux's PAT before the kernel's tables,
// whose entries use both. start is in the kernel's direct map, which the loader's tables lack: read only after.
static void coreEntry(uint64_t argument) {
    struct SmpCoreStart *start = (struct SmpCoreStart *)argument;
    cpuWriteMsr(MSR_EFER, cpuReadMsr(MSR_EFER) | EFER_NO_EXECUTE);
    cpuLoadPat(PAT_LAYOUT);
    cpuEnterTables(kernelPageTable, &start->stackTop, &start->arrived, coreArrive, start);
}

// A started core's room: its per-core copy (whole pages from kmalloc, so aligned as the template), its tables there,
// its IST stacks and its kernel stack, each from vmalloc above a guard page. 0, or -ENOMEM with nothing kept.
static int prepare(struct SmpCoreStart *start) {
    size_t copySize = (perCoreSize() + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1);
    void *copy = kmalloc(copySize, GFP_KERNEL);
    void *stack = vmalloc(KERNEL_STACK_SIZE);
    if (copy == nullptr || stack == nullptr || (uintptr_t)copy % PAGE_SIZE != 0) {
        kfree(copy);
        vfree(stack);
        return -ENOMEM;
    }
    start->perCoreOffset = perCoreMake(copy, start->number);
    start->tables = perCoreIn(start->perCoreOffset, &coreTables);
    cpuTablesInit(start->tables);
    if (exceptionsMakeStacks(start->tables) != 0) {
        kfree(copy);
        vfree(stack);
        return -ENOMEM;
    }
    start->stackBottom = (uintptr_t)stack;
    start->stackTop = (uintptr_t)stack + KERNEL_STACK_SIZE;
    return 0;
}

// The released cores' starts, kept for the next stage's go.
static struct SmpCoreStart **starts;
static size_t released;

// Releases core number onto a start of its own: to start (number below smpCores.started, with room) or parked. False
// when there was no room for a start: the core then stays in the loader's memory.
static bool release(const struct BootInfo *info, unsigned number) {
    struct SmpCoreStart *start = kmalloc(sizeof(*start), GFP_KERNEL);
    if (start == nullptr) {
        return false;
    }
    *start = (struct SmpCoreStart){.number = number};
    if (number < smpCores.started && prepare(start) != 0) {
        logWarning("CPU#%u: no room for its stacks and per-core data; parked", number);
    }
    starts[released++] = start;
    return bootReleaseCore(info, number, coreEntry, (uintptr_t)start) == 0;
}

// Each released core arrived, or is logged as lost; one that reached another's per-core copy panics.
static size_t checkArrivals(const struct BootInfo *info) {
    size_t toStart = 0;
    size_t parked = 0;
    for (size_t index = 0; index < released; index++) {
        const struct SmpCoreStart *start = starts[index];
        if (__atomic_load_n(&start->arrived, __ATOMIC_ACQUIRE) == 0) {
            struct BootCore core = {};
            bootCoreAt(info, start->number, &core);
            logError("CPU#%u (APIC ID %#x) never left the loader's memory", start->number, (unsigned)core.apicId);
        } else if (start->stackTop == 0) {
            parked++;
        } else if (start->seenNumber != start->number) {
            panic("CPU#%u reached CPU#%u's per-core data through GS", start->number, start->seenNumber);
        } else {
            toStart++;
        }
    }
    size_t moved = toStart + parked;
    logInfo("%zu core%s moved off the loader's memory: %zu to start, each through its own GS; %zu parked", moved,
            moved == 1 ? "" : "s", toStart, parked);
    return toStart + parked;
}

size_t smpReleaseCores(const struct BootInfo *info, const struct SmpReleaseSetup *setup) {
    size_t others = info->coreCount - 1;
    if (others == 0) {
        return 0;
    }
    kernelPageTable = setup->pageTable;
    kernelCr4 = setup->cr4;
    starts = kzalloc(others * sizeof(*starts), GFP_KERNEL);
    if (starts == nullptr) {
        logError("no room to release %zu cores; they stay in the loader's memory", others);
        return others;
    }
    for (unsigned number = 1; number <= others; number++) {
        if (!release(info, number)) {
            logError("CPU#%u: no room to release it; it stays in the loader's memory", number);
        }
    }
    smpWaitForArrivals(starts, released, setup->now, ARRIVAL_TIMEOUT_NS);
    return others - checkArrivals(info);
}
