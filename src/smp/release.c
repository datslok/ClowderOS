// Kernel glue, not built into the Windows tests: it runs on the released cores themselves.
#define LOG_PREFIX "smp: "

#include "smp/release.h"

#include "arch/cpu.h"
#include "arch/gdt.h"
#include "arch/interrupt_flag.h"
#include "arch/page.h"
#include "arch/paging.h"
#include "arch/per_core.h"
#include "irq/apic.h"
#include "irq/exceptions.h"
#include "lib/errno.h"
#include "log/log.h"
#include "log/panic.h"
#include "mm/layout.h"
#include "mm/slab.h"
#include "mm/vmalloc.h"
#include "smp/cores.h"
#include "smp/start.h"
#include "smp/topology.h"
#include "smp/tsc_sync.h"

#include <stddef.h>

// Linux's wait for a core to come up (cpuhp_wait_for_sync_state): 10 s, then it is given up.
static constexpr uint64_t CORE_TIMEOUT_NS = 10'000'000'000;

// What a core needs before it can read kernel memory: in the kernel's image, which the loader's tables map too.
static uint64_t kernelPageTable;
static uint64_t kernelCr4;

// A core's GDT and TSS, in its own per-core copy, as Linux's gdt_page and cpu_tss_rw.
PER_CORE static struct CpuTables coreTables;

static_assert(offsetof(struct SmpCoreStart, stackTop) == 0);

// Each core's systems, set before any go: the boot core's order (init/main.c), from a layer above.
static void (*startSystems)(void);

// The boot core's topology: every core's place follows from its APIC ID by these shifts, as Linux's.
static struct Topology bootTopology;

static struct CpuidResult readCpuid(void *, uint32_t leaf, uint32_t subleaf) {
    return cpuid(leaf, subleaf);
}

// Whether the cores have TSC_ADJUST (the boot core's CPUID), the boot core's value and APIC ID, set before any core
// is released; the clock, for the idle checks; the warp test's one run at a time.
static bool hasTscAdjust;
static int64_t bootTscAdjust;
static uint32_t bootApicId;
static uint64_t (*clockNs)(void);
static struct TscWarpTest warpTest;

// Each core's TSC_ADJUST as set, checked from idle.
PER_CORE static struct TscAdjustKeep tscKeep;

static uint64_t readTsc(void *) {
    return cpuReadTsc();
}

static int64_t readTscAdjust(void) {
    return (int64_t)cpuReadMsr(MSR_TSC_ADJUST);
}

static void writeTscAdjust(int64_t value) {
    cpuWriteMsr(MSR_TSC_ADJUST, (uint64_t)value);
}

// Spins until go, as Linux's cpuhp_ap_sync_alive, doing each order the boot core gives meanwhile.
static void waitForGo(struct SmpCoreStart *start) {
    uint32_t done = 0;
    while (__atomic_load_n(&start->go, __ATOMIC_ACQUIRE) == 0) {
        uint32_t order = __atomic_load_n(&start->order, __ATOMIC_ACQUIRE);
        if (order != done) {
            uint32_t kind = __atomic_load_n(&start->orderKind, __ATOMIC_RELAXED);
            if (kind == SMP_ORDER_TSC_RUN) {
                start->warp = tscWarpRun(&warpTest, readTsc, nullptr, start->runCycles);
            } else if (kind == SMP_ORDER_TSC_WRITE) {
                writeTscAdjust(start->tscAdjust);
            }
            done = order;
            __atomic_store_n(&start->answered, done, __ATOMIC_RELEASE);
        }
        cpuRelax();
    }
}

// On the core's own stack and the kernel's tables: the boot core's protections, its own GDT, TSS and GS, the one
// interrupt table; its TSC_ADJUST read; then it says it arrived and waits for go, doing the boot core's orders. Then
// its systems, online, and idle: halted, woken only by what it armed or an interrupt sent to it.
[[noreturn]] static void coreArrive(void *argument) {
    struct SmpCoreStart *start = argument;
    cpuWriteCr0(cpuReadCr0() | CR0_WRITE_PROTECT);
    cpuWriteCr4(cpuReadCr4() | kernelCr4);
    cpuTablesLoad(start->tables);
    perCoreUse(start->perCoreOffset);
    exceptionsStartCore(start->tables);
    exceptionsWatchStack("TASK", start->stackBottom, start->stackTop);
    if (hasTscAdjust) {
        start->tscAdjust = readTscAdjust();
    }
    __atomic_store_n(&start->seenNumber, thisCoreNumber(), __ATOMIC_RELAXED);
    __atomic_store_n(&start->step, SMP_STEP_ARRIVED, __ATOMIC_RELEASE);
    waitForGo(start);
    *THIS_CORE_POINTER(tscKeep) = (struct TscAdjustKeep){.adjusted = start->tscAdjust};
    // Linux's cpu_parse_topology: the core's own CPUID against the boot core's shifts.
    struct Topology own = topologyRead(readCpuid, nullptr, &kernelLog);
    topologyCompare(&kernelLog, start->number, &own, &bootTopology);
    startSystems();
    __atomic_store_n(&start->step, SMP_STEP_ONLINE, __ATOMIC_RELEASE);
    while (true) {
        smpIdleCheck();
        cpuWaitForInterrupt();
    }
}

void smpIdleCheck(void) {
    if (!hasTscAdjust || clockNs == nullptr) {
        return;
    }
    tscAdjustVerify(THIS_CORE_POINTER(tscKeep), thisCoreNumber(), clockNs(), readTscAdjust, writeTscAdjust, &kernelLog);
}

// Where the loader sends the core, on its stack and tables: no-execute and Linux's PAT before the kernel's tables,
// whose entries use both. start is in the kernel's direct map, which the loader's tables lack: read only after.
static void coreEntry(uint64_t argument) {
    struct SmpCoreStart *start = (struct SmpCoreStart *)argument;
    cpuWriteMsr(MSR_EFER, cpuReadMsr(MSR_EFER) | EFER_NO_EXECUTE);
    cpuLoadPat(PAT_LAYOUT);
    cpuEnterTables(kernelPageTable, &start->stackTop, &start->step, coreArrive, start);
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

// The released cores' starts, for the go; and the loader's APIC IDs, kept for the MADT's check.
static struct SmpCoreStart **starts;
static size_t released;

// Releases core number onto a start of its own: to start (number below smpCores.started, with room) or parked. False
// when there was no room for a start: the core then stays in the loader's memory.
static bool release(const struct BootInfo *info, unsigned number) {
    struct SmpCoreStart *start = kmalloc(sizeof(*start), GFP_KERNEL);
    if (start == nullptr) {
        return false;
    }
    struct BootCore core = {};
    bootCoreAt(info, number, &core);
    *start = (struct SmpCoreStart){.number = number, .apicId = core.apicId};
    if (number < smpCores.started && prepare(start) != 0) {
        logWarning("CPU#%u: no room for its stacks and per-core data; parked", number);
    }
    starts[released++] = start;
    return bootReleaseCore(info, number, coreEntry, (uintptr_t)start) == 0;
}

// Each released core arrived, or is logged as lost; one that reached another's per-core copy panics. Returns how
// many arrived.
static size_t checkArrivals(void) {
    size_t toStart = 0;
    size_t parked = 0;
    for (size_t index = 0; index < released; index++) {
        const struct SmpCoreStart *start = starts[index];
        if (__atomic_load_n(&start->step, __ATOMIC_ACQUIRE) < SMP_STEP_ARRIVED) {
            logError("CPU#%u (APIC ID %#x) never left the loader's memory", start->number, (unsigned)start->apicId);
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
    return moved;
}

// The MADT's enabled cores against the boot core and those released, by APIC ID, each one on a list only logged; then
// Linux's topology lines over the MADT's cores (as Linux counts them), else the loader's.
static void compareAndLogTopology(const struct Madt *madt, uint32_t bootApicId) {
    uint32_t *madtIds = madt != nullptr ? kmalloc((madt->cpuCount + 1) * sizeof(uint32_t), GFP_KERNEL) : nullptr;
    uint32_t *loaderIds = kmalloc((released + 1) * sizeof(uint32_t), GFP_KERNEL);
    if (loaderIds == nullptr || (madt != nullptr && madtIds == nullptr)) {
        logError("no room to compare the cores with the MADT");
    } else {
        loaderIds[0] = bootApicId;
        for (size_t index = 0; index < released; index++) {
            loaderIds[index + 1] = starts[index]->apicId;
        }
        size_t madtCount = 0;
        for (size_t index = 0; madt != nullptr && index < madt->cpuCount; index++) {
            if (madt->cpus[index].enabled) {
                madtIds[madtCount++] = madt->cpus[index].apicId;
            }
        }
        if (madt != nullptr) {
            smpCompareCores(&kernelLog, madtIds, madtCount, loaderIds, released + 1);
        }
        bool fromMadt = madt != nullptr && madtCount > 0;
        topologyLog(&kernelLog, &bootTopology, fromMadt ? madtIds : loaderIds, fromMadt ? madtCount : released + 1);
    }
    kfree(madtIds);
    kfree(loaderIds);
}

size_t smpReleaseCores(const struct BootInfo *info, const struct SmpReleaseSetup *setup) {
    bootTopology = topologyRead(readCpuid, nullptr, &kernelLog);
    hasTscAdjust = cpuHas(CPU_TSC_ADJUST);
    bootTscAdjust = hasTscAdjust ? readTscAdjust() : 0;
    size_t others = info->coreCount - 1;
    struct BootCore boot = {};
    if (bootCoreAt(info, 0, &boot) && others > 0) {
        starts = kzalloc(others * sizeof(*starts), GFP_KERNEL);
    }
    bootApicId = boot.apicId;
    if (others > 0 && starts == nullptr) {
        logError("no room to release %zu cores; they stay in the loader's memory", others);
        return others;
    }
    kernelPageTable = setup->pageTable;
    kernelCr4 = setup->cr4;
    for (unsigned number = 1; number <= others; number++) {
        if (!release(info, number)) {
            logError("CPU#%u: no room to release it; it stays in the loader's memory", number);
        }
    }
    smpWaitForStep(starts, released, SMP_STEP_ARRIVED, setup->now, CORE_TIMEOUT_NS);
    size_t arrived = released > 0 ? checkArrivals() : 0;
    compareAndLogTopology(info->loaderCores != nullptr ? setup->madt : nullptr, boot.apicId);
    return others - arrived;
}

// Gives start's core an order: the kind, then the order's number with release, so the core sees the kind with it.
static void giveOrder(struct SmpCoreStart *start, uint32_t kind) {
    __atomic_store_n(&start->orderKind, kind, __ATOMIC_RELAXED);
    __atomic_store_n(&start->order, start->order + 1, __ATOMIC_RELEASE);
}

// Waits Linux's 10 s for the core to answer its last order: false when it never did.
static bool awaitAnswer(struct SmpCoreStart *start) {
    uint64_t began = clockNs();
    while (__atomic_load_n(&start->answered, __ATOMIC_ACQUIRE) != start->order) {
        if (clockNs() - began >= CORE_TIMEOUT_NS) {
            logError("CPU#%u never answered; parked", start->number);
            start->tscFailed = true;
            return false;
        }
        cpuRelax();
    }
    return true;
}

// Core number's TSC_ADJUST as set: the boot core's, else its start's, found where the release put it (number - 1)
// unless a release failed before it.
static int64_t tscAdjustOf(size_t number) {
    if (number == 0) {
        return bootTscAdjust;
    }
    if (number <= released && starts[number - 1]->number == number) {
        return starts[number - 1]->tscAdjust;
    }
    for (size_t index = 0; index < released; index++) {
        if (starts[index]->number == number) {
            return starts[index]->tscAdjust;
        }
    }
    return bootTscAdjust;
}

// Linux's tsc_store_and_check_tsc_adjust for a core after its package's first: the reference's value written. Linux
// warns only when the firmware values differ; this, when the core's differs from the reference's as set.
static void copyTscAdjust(struct SmpCoreStart *start, size_t reference) {
    static bool warned;
    int64_t value = tscAdjustOf(reference);
    if (start->tscAdjust == value) {
        return;
    }
    if (!warned) {
        logWriteTo(&kernelLog, LOG_WARNING, "[Firmware Bug]: TSC ADJUST differs within socket(s), fixing all errors");
        warned = true;
    }
    start->tscAdjust = value;
    giveOrder(start, SMP_ORDER_TSC_WRITE);
    awaitAnswer(start);
}

// Linux's check_tsc_sync_source and _target, the boot core the source: runs until no warp, moving the core's
// TSC_ADJUST between runs; a warp left marks the core failed, to be parked. Lines without the smp prefix, as Linux's.
static bool testTsc(struct SmpCoreStart *start, unsigned ms, uint64_t tscHz) {
    for (unsigned tries = hasTscAdjust ? TSC_SYNC_TRIES : 1;; tries--) {
        warpTest = (struct TscWarpTest){};
        start->runCycles = tscHz / 1000 * ms;
        giveOrder(start, SMP_ORDER_TSC_RUN);
        tscWarpRun(&warpTest, readTsc, nullptr, start->runCycles);
        if (!awaitAnswer(start)) {
            return false;
        }
        struct TscSyncVerdict verdict = tscSyncJudge(&warpTest, start->warp, tries);
        if (verdict.outcome == TSC_SYNC_PASSED) {
            logWriteTo(&kernelLog, LOG_DEBUG, "TSC synchronization [CPU#0 -> CPU#%u]: passed", start->number);
            return true;
        }
        if (verdict.outcome == TSC_SYNC_FAILED) {
            // Linux turns the TSC clock off for every core; ours parks this one (the user's choice, Dec 3, 2026).
            logWriteTo(&kernelLog, LOG_WARNING, "TSC synchronization [CPU#0 -> CPU#%u]:", start->number);
            logWriteTo(&kernelLog, LOG_WARNING, "Measured %llu cycles TSC warp between CPUs; CPU#%u left parked",
                       (unsigned long long)warpTest.maxWarp, start->number);
            if (warpTest.randomWarps) {
                logWriteTo(&kernelLog, LOG_WARNING, "TSC warped randomly between CPUs");
            }
            start->tscFailed = true;
            return false;
        }
        start->tscAdjust += verdict.adjustBy;
        logWriteTo(&kernelLog, LOG_WARNING, "TSC ADJUST compensate: CPU%u observed %lld warp. Adjust: %lld",
                   start->number, (long long)verdict.adjustBy, (long long)start->tscAdjust);
        giveOrder(start, SMP_ORDER_TSC_WRITE);
        if (!awaitAnswer(start)) {
            return false;
        }
    }
}

// Every core to start, in turn, checked against the boot core while it waits for go (smp/tsc_sync.h): a copy of its
// package's value, a test, or nothing; interrupts off, as Linux's runs.
static void syncTscs(const struct SmpStartSetup *setup) {
    struct TscSyncPackages passed = {
        .packages = kmalloc((released + 1) * sizeof(uint32_t), GFP_KERNEL),
        .references = kmalloc((released + 1) * sizeof(size_t), GFP_KERNEL),
        .capacity = released + 1,
    };
    if (passed.packages == nullptr || passed.references == nullptr) {
        logError("no room to check the cores' TSCs; each copies the boot core's TSC_ADJUST");
        passed.capacity = 0;
    }
    uint64_t flags = cpuInterruptsSave();
    tscSyncPassed(&passed, topologyUnit(&bootTopology, TOPOLOGY_PACKAGE, bootApicId), 0);
    bool reliable = setup->tscReliable && !setup->tscTest;
    for (size_t index = 0; index < released; index++) {
        struct SmpCoreStart *start = starts[index];
        if (__atomic_load_n(&start->step, __ATOMIC_ACQUIRE) < SMP_STEP_ARRIVED || start->stackTop == 0) {
            continue;
        }
        uint32_t package = topologyUnit(&bootTopology, TOPOLOGY_PACKAGE, start->apicId);
        struct TscSyncChoice choice = passed.capacity == 0 ? (struct TscSyncChoice){.step = TSC_SYNC_COPY}
                                                           : tscSyncChoose(&passed, package, hasTscAdjust, reliable);
        if (choice.step == TSC_SYNC_COPY) {
            copyTscAdjust(start, choice.reference);
        } else if (choice.step == TSC_SYNC_TEST && !testTsc(start, choice.ms, setup->tscHz)) {
            continue;
        }
        tscSyncPassed(&passed, package, start->number);
    }
    cpuInterruptsRestore(flags);
    kfree(passed.packages);
    kfree(passed.references);
}

void smpStartCores(const struct SmpStartSetup *setup) {
    logInfo("Bringing up secondary CPUs ...");
    startSystems = setup->systems;
    clockNs = setup->now;
    *THIS_CORE_POINTER(tscKeep) = (struct TscAdjustKeep){.adjusted = bootTscAdjust};
    syncTscs(setup);
    size_t toStart = 0;
    for (size_t index = 0; index < released; index++) {
        struct SmpCoreStart *start = starts[index];
        if (__atomic_load_n(&start->step, __ATOMIC_ACQUIRE) < SMP_STEP_ARRIVED) {
            continue;
        }
        if (start->stackTop == 0 || start->tscFailed) {
            apicSendInit(apicThisCore(), start->apicId);
            continue;
        }
        __atomic_store_n(&start->go, 1, __ATOMIC_RELEASE);
        starts[toStart++] = start;
    }
    smpWaitForStep(starts, toStart, SMP_STEP_ONLINE, setup->now, CORE_TIMEOUT_NS);
    unsigned *online = kmalloc((toStart + 1) * sizeof(unsigned), GFP_KERNEL);
    size_t onlineCount = 0;
    for (size_t index = 0; index < toStart; index++) {
        const struct SmpCoreStart *start = starts[index];
        if (__atomic_load_n(&start->step, __ATOMIC_ACQUIRE) < SMP_STEP_ONLINE) {
            logError("CPU#%u (APIC ID %#x) never came online", start->number, (unsigned)start->apicId);
        } else if (online != nullptr) {
            online[onlineCount++] = start->number;
        }
    }
    smpLogBroughtUp(&kernelLog, smpCores.possible, online, onlineCount);
    kfree(online);
}
