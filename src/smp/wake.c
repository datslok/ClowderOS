// Kernel glue, not built into the Windows tests: it runs on the woken cores themselves.
#define LOG_PREFIX "smp: "

#include "smp/wake.h"

#include "arch/apic.h"
#include "arch/cpu.h"
#include "arch/fpu.h"
#include "arch/gdt.h"
#include "arch/idle.h"
#include "arch/interrupt_flag.h"
#include "arch/page.h"
#include "arch/per_core.h"
#include "arch/syscall.h"
#include "arch/trampoline.h"
#include "irq/apic.h"
#include "irq/exceptions.h"
#include "lib/errno.h"
#include "lib/time_units.h"
#include "log/log.h"
#include "log/panic.h"
#include "mm/kernel_mtrr.h"
#include "mm/layout.h"
#include "mm/slab.h"
#include "mm/vmalloc.h"
#include "smp/cores.h"
#include "smp/kernel_backtrace.h"
#include "smp/kernel_call.h"
#include "smp/kernel_stop.h"
#include "smp/kernel_trampoline.h"
#include "smp/start.h"
#include "smp/topology.h"
#include "smp/tsc_sync.h"

#include <stddef.h>

// Linux's wait for a core to come up (cpuhp_wait_for_sync_state): 10 s, then it is given up.
static constexpr uint64_t CORE_TIMEOUT_NS = 10'000'000'000;

// What a core needs before it can read kernel memory, set before any wake.
static uint64_t kernelPageTable;
static uint64_t kernelCr4;

// A core's GDT and TSS, in its own per-core copy, as Linux's gdt_page and cpu_tss_rw.
PER_CORE static struct CpuTables coreTables;

// Each core's systems, set before any go: the boot core's order (init/main.c), from a layer above.
static void (*startSystems)(void);
static void (*idleWork)(void);

// The boot core's topology: every core's place follows from its APIC ID by these shifts, as Linux's.
static struct Topology bootTopology;

// Each core's last-level cache ID by number, from its own CPUID as it arrives, as Linux's per-core llc_id; nullptr
// when memory ran out, every core then read as sharing one.
static uint32_t *cacheIds;

static struct CpuidResult readCpuid(void *, uint32_t leaf, uint32_t subleaf) {
    return cpuid(leaf, subleaf);
}

// Whether the cores have TSC_ADJUST (the boot core's CPUID), the boot core's value and APIC ID, set before any core
// is woken; the clock, for the waits and the idle checks; the warp test's one run at a time.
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
// interrupt table; the boot core's MTRRs, before it writes anything shared; its TSC_ADJUST read; then it says it
// arrived and waits for go, doing the boot core's orders. Then its systems, online, and idle: halted, woken only by
// what it armed or an interrupt sent to it.
[[noreturn]] static void coreArrive(struct SmpCoreStart *start) {
    cpuWriteCr0(cpuReadCr0() | CR0_WRITE_PROTECT);
    cpuWriteCr4(cpuReadCr4() | kernelCr4);
    cpuTablesLoad(start->tables);
    perCoreUse(start->perCoreOffset);
    exceptionsStartCore(start->tables);
    syscallStartCore(&start->tables->tss, cpuIsIntel());
    fpuStartCore(&fpuKernel);
    exceptionsWatchTask(start->stackBottom, start->stackTop);
    mtrrKernelSyncThisCore(start->number);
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
    if (cacheIds != nullptr) {
        cacheIds[start->number] = topologyCacheId(readCpuid, nullptr, &own, start->apicId);
    }
    startSystems();
    smpStopCoreOnline(start->number);
    // A flush across cores asks only the online ones (mm/tlb.h): one that missed this core read the online cores
    // before the bit was set, so it changed the tables before this flush, which drops what the core held.
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    cpuFlushAllTlb(cpuReadCr4());
    __atomic_store_n(&start->step, SMP_STEP_ONLINE, __ATOMIC_RELEASE);
    while (true) {
        idleWork();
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

// Where the climb calls, on the core's own stack, still on the trampoline's table: the kernel's own, as Linux's
// secondary_startup_64 loads init_top_pgt first. The stack is in the kernel's half, which both tables map.
[[noreturn]] static void trampolineArrive(void *argument) {
    cpuWriteCr3(kernelPageTable);
    coreArrive(argument);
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
    if (exceptionsMakeStacks(start->tables, start->perCoreOffset) != 0) {
        kfree(copy);
        vfree(stack);
        return -ENOMEM;
    }
    start->stackBottom = (uintptr_t)stack;
    start->stackTop = (uintptr_t)stack + KERNEL_STACK_SIZE;
    return 0;
}

// Every core but the boot core, numbered from 1 in the MADT's order, for the go; those with no stack are asleep.
static struct SmpCoreStart **starts;
static size_t released;

// The list the climb searches, kept for the kernel's life: a core that never arrived may still read it.
static struct TrampolineCore *climbList;

static void delayUs(uint64_t us) {
    uint64_t end = clockNs() + us * NS_PER_US;
    while (clockNs() < end) {
        cpuRelax();
    }
}

// Core number's start: room for it when it is among the first smpCores.started and the boot core's APIC can name it
// (an xAPIC names IDs below 0xff), else asleep with no stack. False with no room for the start itself.
static bool addStart(uint32_t apicId, unsigned number, bool xapic) {
    struct SmpCoreStart *start = kmalloc(sizeof(*start), GFP_KERNEL);
    if (start == nullptr) {
        return false;
    }
    *start = (struct SmpCoreStart){.number = number, .apicId = apicId};
    starts[released++] = start;
    if (number >= smpCores.started) {
        return true;
    }
    if (xapic && apicId >= 0xff) {
        logError("CPU %u has invalid APIC ID %x. Aborting bringup", number, (unsigned)apicId);
    } else if (prepare(start) != 0) {
        logWarning("CPU#%u: no room for its stacks and per-core data; left asleep", number);
    }
    return true;
}

// Linux's native_kick_ap for each core of one kind (primary threads, or their siblings), then the wait for each to
// arrive, as Linux's cpuhp_bp_sync_alive. Returns how many were woken.
static size_t wakeKind(const struct ApicWakeDelays *delays, uint8_t vector, bool primaries) {
    struct SmpCoreStart **woken = kmalloc(released * sizeof(*woken), GFP_KERNEL);
    if (woken == nullptr) {
        logError("no room to wake the cores");
        return 0;
    }
    size_t count = 0;
    for (size_t index = 0; index < released; index++) {
        struct SmpCoreStart *start = starts[index];
        if (start->stackTop == 0 || topologyIsPrimaryThread(&bootTopology, start->apicId) != primaries) {
            continue;
        }
        int error = apicWakeCore(apicThisCore(), start->apicId, vector, delays);
        if (error != 0) {
            logError("do_boot_cpu failed(%d) to wakeup CPU#%u", error, start->number);
            continue;
        }
        woken[count++] = start;
    }
    smpWaitForStep(woken, count, SMP_STEP_ARRIVED, clockNs, CORE_TIMEOUT_NS);
    for (size_t index = 0; index < count; index++) {
        if (__atomic_load_n(&woken[index]->step, __ATOMIC_ACQUIRE) < SMP_STEP_ARRIVED) {
            logError("CPU%u failed to report alive state", woken[index]->number);
        }
    }
    kfree(woken);
    return count;
}

// Each woken core arrived, or was logged as lost; one that reached another's per-core copy panics. Every core not
// woken gets INIT, the wait-for-SIPI state Linux leaves a core it never wakes: firmware may have parked it in memory
// the buddy is about to hand out. Returns how many to start never arrived.
static size_t checkArrivals(uint64_t tookNs) {
    size_t arrived = 0;
    size_t asleep = 0;
    size_t lost = 0;
    for (size_t index = 0; index < released; index++) {
        struct SmpCoreStart *start = starts[index];
        bool came = __atomic_load_n(&start->step, __ATOMIC_ACQUIRE) >= SMP_STEP_ARRIVED;
        if (start->stackTop == 0) {
            apicSendInit(apicThisCore(), start->apicId);
            asleep++;
        } else if (!came) {
            lost++;
        } else if (start->seenNumber != start->number) {
            panic("CPU#%u reached CPU#%u's per-core data through GS", start->number, start->seenNumber);
        } else {
            arrived++;
        }
    }
    logInfo("%zu core%s woken through the trampoline in %llu us, each through its own GS; %zu left asleep", arrived,
            arrived == 1 ? "" : "s", (unsigned long long)(tookNs / NS_PER_US), asleep);
    return lost;
}

// Linux's topology lines over the MADT's enabled cores, as Linux counts them.
static void logTopology(const struct Madt *madt) {
    uint32_t *ids = kmalloc((madt->cpuCount + 1) * sizeof(uint32_t), GFP_KERNEL);
    if (ids == nullptr) {
        logError("no room for the topology's lines");
        return;
    }
    size_t count = 0;
    for (size_t index = 0; index < madt->cpuCount; index++) {
        if (madt->cpus[index].enabled) {
            ids[count++] = madt->cpus[index].apicId;
        }
    }
    topologyLog(&kernelLog, &bootTopology, ids, count);
    kfree(ids);
}

// The MADT's enabled cores but the boot core, up to Linux's nr_cpu_ids, each with a start; the climb's list of those
// with a stack. False with no room.
static bool makeStarts(const struct Madt *madt) {
    starts = kzalloc(madt->enabledCount * sizeof(*starts), GFP_KERNEL);
    climbList = kzalloc(madt->enabledCount * sizeof(*climbList), GFP_KERNEL);
    if (starts == nullptr || climbList == nullptr) {
        return false;
    }
    bool xapic = apicThisCore()->ops == &apicXapicOps;
    unsigned number = 1;
    for (size_t index = 0; index < madt->cpuCount; index++) {
        const struct MadtCpu *cpu = &madt->cpus[index];
        if (!cpu->enabled || cpu->apicId == bootApicId) {
            continue;
        }
        if (number >= smpCores.possible) {
            // Past nr_cpu_ids: never numbered, as Linux's; still sent INIT, out of firmware's memory.
            if (!xapic || cpu->apicId < 0xff) {
                apicSendInit(apicThisCore(), cpu->apicId);
            }
        } else if (!addStart(cpu->apicId, number++, xapic)) {
            return false;
        }
    }
    return true;
}

size_t smpWakeCores(const struct SmpWakeSetup *setup) {
    bootTopology = topologyRead(readCpuid, nullptr, &kernelLog);
    hasTscAdjust = cpuHas(CPU_TSC_ADJUST);
    bootTscAdjust = hasTscAdjust ? readTscAdjust() : 0;
    bootApicId = apicCoreId();
    cacheIds = kzalloc(smpCores.possible * sizeof(*cacheIds), GFP_KERNEL);
    if (cacheIds != nullptr) {
        cacheIds[0] = topologyCacheId(readCpuid, nullptr, &bootTopology, bootApicId);
    }
    kernelPageTable = setup->pageTable;
    kernelCr4 = setup->cr4;
    clockNs = setup->now;
    if (setup->madt == nullptr) {
        return 0;
    }
    logTopology(setup->madt);
    if (setup->madt->enabledCount <= 1) {
        return 0;
    }
    if (!makeStarts(setup->madt)) {
        logError("no room to wake the other cores");
        return released;
    }
    uint32_t climbCount = 0;
    for (size_t index = 0; index < released; index++) {
        const struct SmpCoreStart *start = starts[index];
        if (start->stackTop != 0) {
            climbList[climbCount++] = (struct TrampolineCore){
                .apicId = start->apicId, .stackTop = start->stackTop, .argument = (uint64_t)(uintptr_t)start};
        }
    }
    const struct ApicWakeDelays delays = {
        .delayUs = delayUs,
        .initUs = smpInitDelayUs(cpuVendorOf(cpuid(0, 0)), cpuFamily(), smpConfig.cpuInitUdelay),
    };
    uint64_t began = clockNs();
    if (climbCount > 0) {
        uint8_t vector = kernelTrampolineArm(climbList, climbCount, trampolineArrive);
        wakeKind(&delays, vector, true);
        wakeKind(&delays, vector, false);
    }
    return checkArrivals(clockNs() - began);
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
    idleWork = setup->idle;
    clockNs = setup->now;
    *THIS_CORE_POINTER(tscKeep) = (struct TscAdjustKeep){.adjusted = bootTscAdjust};
    syncTscs(setup);
    smpStopStart(smpCores.possible, bootApicId, setup->now);
    smpBacktraceStart(setup->now);
    smpCallStart();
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
        smpStopKnowCore(start->number, start->apicId);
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

const struct Topology *smpTopology(void) {
    return &bootTopology;
}

uint32_t smpCacheId(unsigned number) {
    return cacheIds != nullptr && number < smpCores.possible ? cacheIds[number] : 0;
}
