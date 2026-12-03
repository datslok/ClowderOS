#include "mm/kernel_mtrr.h"

#include "arch/cpu.h"
#include "arch/sections.h"
#include "log/log.h"
#include "mm/mtrr.h"

// Read once on the boot core, then only read: each core copies it as it arrives (later, after sleep too).
RO_AFTER_INIT static struct MtrrState bootState;
RO_AFTER_INIT static bool selfSnoop;
// What any core's copy changed (MTRR_CHANGE_*), from every core at once: Linux's smp_changes_mask.
static unsigned changesSeen;
// test-mtrr-check: each core copies twice, the second finding nothing.
static bool testCheck;

static uint64_t readMsr(void *, uint32_t msr) {
    return cpuReadMsr(msr);
}

static void writeMsr(void *, uint32_t msr, uint64_t value) {
    cpuWriteMsr(msr, value);
}

// The CR4 Linux's cache_disable saves, here on the core's own stack: Linux keeps it in a static under a global lock.
struct Saved {
    uint64_t cr4;
};

// Linux's maybe_flush_caches.
static void flushCaches(void *) {
    if (!selfSnoop) {
        cpuWriteBackCaches();
    }
}

static void flushTlb(void *) {
    cpuWriteCr3(cpuReadCr3());
}

// Linux's cache_disable up to the MTRRs: the no-fill mode (CD on, NW off), flushed, global pages off, the TLB flushed.
static void cachesOff(void *context) {
    struct Saved *saved = context;
    cpuWriteCr0((cpuReadCr0() | CR0_CACHE_DISABLE) & ~CR0_NOT_WRITE_THROUGH);
    flushCaches(context);
    saved->cr4 = cpuReadCr4();
    cpuWriteCr4(saved->cr4 & ~CR4_GLOBAL_PAGES);
    flushTlb(context);
}

// Linux's cache_enable after the MTRRs: CD off, CR4 put back.
static void cachesOn(void *context) {
    const struct Saved *saved = context;
    cpuWriteCr0(cpuReadCr0() & ~CR0_CACHE_DISABLE);
    cpuWriteCr4(saved->cr4);
}

static struct MtrrCpu thisCpu(unsigned core) {
    return (struct MtrrCpu){
        .hasMtrr = cpuHas(CPU_MTRR),
        .vendor = cpuVendorOf(cpuid(0, 0)),
        .family = cpuFamily(),
        .physicalBits = cpuPhysicalAddressBits(),
        .core = core,
    };
}

void mtrrKernelStart(void) {
    selfSnoop = cpuHas(CPU_SELF_SNOOP);
    const struct MtrrCpu cpu = thisCpu(0);
    mtrrRead(&bootState, &cpu, &(struct MtrrOps){.read = readMsr, .write = writeMsr}, &kernelLog, mtrrConfig.debug);
}

void mtrrKernelSyncThisCore(unsigned core) {
    struct Saved saved = {};
    const struct MtrrOps ops = {
        .read = readMsr,
        .write = writeMsr,
        .cachesOff = cachesOff,
        .flushCaches = flushCaches,
        .flushTlb = flushTlb,
        .cachesOn = cachesOn,
        .context = &saved,
    };
    const struct MtrrCpu cpu = thisCpu(core);
    __atomic_fetch_or(&changesSeen, mtrrSync(&bootState, &cpu, &ops, &kernelLog), __ATOMIC_RELAXED);
    if (testCheck && bootState.used) {
        unsigned left = mtrrSync(&bootState, &cpu, &ops, &kernelLog);
        logWriteTo(&kernelLog, left == 0 ? LOG_INFO : LOG_ERR, "mtrr: test-mtrr-check: CPU#%u %s the boot core's", core,
                   left == 0 ? "matches" : "still differs from");
    }
}

void mtrrKernelWarn(void) {
    mtrrWarn(&kernelLog, __atomic_load_n(&changesSeen, __ATOMIC_RELAXED));
}

void mtrrKernelTestCheck(void) {
    testCheck = true;
}
