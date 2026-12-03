// Kernel glue, not built into the Windows tests: the backtraces run on the cores themselves.
#include "smp/kernel_backtrace.h"

#include "arch/idle.h"
#include "arch/per_core.h"
#include "irq/apic.h"
#include "irq/exceptions.h"
#include "irq/nmi.h"
#include "lib/bitmap.h"
#include "log/panic.h"
#include "mm/slab.h"
#include "smp/backtrace.h"
#include "smp/kernel_stop.h"

static bool backtraceIdle;

static const struct Setting BACKTRACE_SETTINGS[] = {
    {.name = "nmi_backtrace.backtrace_idle", .type = SETTING_BOOL, .variable = &backtraceIdle},
};
const struct SettingsTable smpBacktraceSettings = SETTINGS_TABLE(BACKTRACE_SETTINGS);

// Linux's show_regs for an NMI's frame; its dump_stack for this core's own, from this function's caller.
static void show(struct Log *log, const struct InterruptFrame *frame) {
    if (frame != nullptr) {
        exceptionShowRegisters(log, frame);
        return;
    }
    uintptr_t returnAddresses[PANIC_FRAMES_MAX];
    size_t count = panicWalk((uintptr_t)__builtin_frame_address(0), returnAddresses);
    panicWriteCallTrace(log, LOG_WARNING, returnAddresses, count, panicCurrentSetup()->symbols);
}

static const struct SymbolTable *symbols(void) {
    return panicCurrentSetup()->symbols;
}

// The clock is set by smpBacktraceStart: time/ is smp/'s layer, so it comes from init.
static struct SmpBacktraceOps ops = {.sendNmi = apicSendNmi, .inIdle = cpuInIdle, .show = show, .symbols = symbols};
static struct SmpBacktrace backtrace = {.ops = &ops};

// Linux's nmi_cpu_backtrace_handler, "arch_bt", after the stop's.
static int backtraceNmi(enum NmiType, struct InterruptFrame *frame) {
    return smpBacktraceTake(&backtrace, thisCoreNumber(), frame, nmiThisCoreLog()) ? NMI_HANDLED : NMI_DONE;
}

static struct NmiAction backtraceAction = {.handler = backtraceNmi, .name = "arch_bt"};

void smpBacktraceStart(uint64_t (*now)(void)) {
    struct SmpCoresKnown cores = smpCoresKnown();
    if (cores.possible == 0) {
        return;
    }
    size_t words = bitmapWords(cores.possible);
    uint64_t *pending = kzalloc(words * sizeof(uint64_t), GFP_KERNEL);
    uint64_t *asked = kzalloc(words * sizeof(uint64_t), GFP_KERNEL);
    if (pending == nullptr || asked == nullptr) {
        kfree(pending);
        kfree(asked);
        return;
    }
    ops.now = now;
    backtrace.online = cores.online;
    backtrace.pending = pending;
    backtrace.asked = asked;
    backtrace.apicIds = cores.apicIds;
    backtrace.idle = backtraceIdle;
    nmiRegister(&nmiHandlers, NMI_LOCAL, &backtraceAction, false);
    // Last, with release ordering: a core reading possible non-zero finds the rest in place.
    __atomic_store_n(&backtrace.possible, cores.possible, __ATOMIC_RELEASE);
}

static bool started(void) {
    return __atomic_load_n(&backtrace.possible, __ATOMIC_ACQUIRE) != 0;
}

bool smpBacktraceAll(void) {
    if (!started() || !smpBacktraceSend(&backtrace, thisCoreNumber(), -1, &kernelLog)) {
        return false;
    }
    smpBacktraceReport(&backtrace, &kernelLog);
    return true;
}

// Whether the panic's own backtrace was sent: one already running (another core's request) is not the panic's to end.
static bool panicSent;

// Linux's trigger_allbutcpu_cpu_backtrace, as its panic has printed its own call trace.
void smpBacktraceOthersForPanic(void) {
    panicSent = started() && smpBacktraceSend(&backtrace, thisCoreNumber(), (int)thisCoreNumber(), nullptr);
}

void smpBacktraceReportForPanic(struct Log *log) {
    if (panicSent) {
        smpBacktraceReport(&backtrace, log);
    }
}
