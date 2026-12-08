#include "proc/kernel_exec.h"

#include "arch/cpu.h"
#include "arch/interrupt_flag.h"
#include "arch/segments.h"
#include "log/log.h"
#include "mm/slab.h"
#include "mm/vmalloc.h"
#include "proc/kernel_vdso.h"
#include "random/kernel_random.h"

static bool randomizeOff;
static bool fsGsBaseOff;
static bool vdsoOn = true;

static const struct Setting EXEC_SETTINGS[] = {
    {.name = "norandmaps", .type = SETTING_BOOL, .variable = &randomizeOff},
    {.name = "nofsgsbase", .type = SETTING_BOOL, .variable = &fsGsBaseOff},
    {.name = "vdso", .type = SETTING_BOOL, .variable = &vdsoOn},
};
const struct SettingsTable execSettings = SETTINGS_TABLE(EXEC_SETTINGS);

// MINSIGSTKSZ (arch/x86/include/uapi/asm/signal.h), until signals: Linux tells its signal frame's size, which
// grows with the XSAVE area (ROADMAP.md).
static constexpr uint64_t SIGNAL_STACK_MIN = 2048;

// The running core's generator takes interrupts off while it is used (random/kernel_random.h).
static void randomWords(void *context, uint64_t words[EXEC_RANDOM_WORDS]) {
    (void)context;
    uint64_t flags = cpuInterruptsSave();
    randomBytes(kernelRandom(), words, EXEC_RANDOM_WORDS * sizeof words[0]);
    cpuInterruptsRestore(flags);
}

// Linux's kvmalloc: kmalloc's classes where they fit, vmalloc past them, so a large stack never needs contiguous
// pages.
static void *allocate(void *context, size_t size) {
    (void)context;
    return size <= SLAB_LARGEST_CLASS ? kmalloc(size, GFP_KERNEL) : vmalloc(size);
}

static void release(void *context, void *buffer, size_t size) {
    (void)context;
    if (size <= SLAB_LARGEST_CLASS) {
        kfree(buffer);
    } else {
        vfree(buffer);
    }
}

// Linux's HWCAP2_FSGSBASE (arch/x86/include/uapi/asm/hwcap2.h): programs may use the instructions.
static constexpr uint64_t HWCAP2_FSGSBASE = 1u << 1;

// Linux's identify_cpu and its nofsgsbase, its line only where the CPU has the instructions.
static void startSegments(void) {
    bool has = cpuHas(CPU_FSGSBASE);
    if (has && fsGsBaseOff) {
        logInfo("FSGSBASE disabled via kernel command line");
    }
    segmentsStartBoot(has && !fsGsBaseOff);
}

static struct ExecContext kernelContext;

void execStart(const struct AddressSpaceMemory *spaces, bool rdpid) {
    startSegments();
    kernelContext = (struct ExecContext){
        .memory = spaces,
        .random = randomWords,
        .allocate = allocate,
        .free = release,
        .randomize = !randomizeOff,
        // Linux's ELF_HWCAP: CPUID leaf 1's EDX.
        .hardwareCaps = cpuid(1, 0).edx,
        .hardwareCaps2 = segmentsFsGsBase ? HWCAP2_FSGSBASE : 0,
        .signalStackMin = SIGNAL_STACK_MIN,
        .vdso = vdsoOn ? vdsoStart(spaces, rdpid) : nullptr,
        .uid = 0,
        .gid = 0,
    };
}

const struct ExecContext *execKernelContext(void) {
    return &kernelContext;
}
