#include "mce/kernel_mce.h"

#include "arch/cpu.h"
#include "irq/exceptions.h"
#include "irq/work.h"
#include "log/log.h"
#include "log/panic.h"
#include "mce/mce.h"
#include "time/kernel_clock.h"
#include "time/kernel_timer.h"

static uint64_t readMsr(void *, uint32_t msr) {
    return cpuReadMsr(msr);
}

static void writeMsr(void *, uint32_t msr, uint64_t value) {
    cpuWriteMsr(msr, value);
}

static void enable(void *) {
    cpuWriteCr4(cpuReadCr4() | CR4_MCE);
}

static const struct MceOps CPU_OPS = {.read = readMsr, .write = writeMsr, .enable = enable};

// The core's initial APIC ID, Linux's topo.initial_apicid: x2APIC's 32 bits from CPUID 0xb, else CPUID 1's 8.
static uint32_t initialApicId(void) {
    if (cpuid(0, 0).eax >= 0xb && cpuid(0xb, 0).ebx != 0) {
        return cpuid(0xb, 0).edx;
    }
    return cpuid(1, 0).ebx >> 24;
}

static struct MceCpu readCpu(void) {
    enum MceVendor vendor = cpuIsIntel() ? MCE_VENDOR_INTEL : cpuIsAmd() ? MCE_VENDOR_AMD : MCE_VENDOR_UNKNOWN;
    bool available = cpuHas(CPU_MCE) && cpuHas(CPU_MCA);
    uint32_t microcode = 0;
    if (available && vendor == MCE_VENDOR_INTEL) {
        microcode = cpuIntelMicrocode();
    } else if (available && vendor == MCE_VENDOR_AMD) {
        microcode = cpuAmdMicrocode();
    }
    return (struct MceCpu){
        .available = available,
        .smca = vendor == MCE_VENDOR_AMD && cpuHas(CPU_SMCA),
        .vendor = vendor,
        .family = cpuFamily(),
        .model = cpuModel(),
        .stepping = cpuStepping(),
        .overflowRecovery = vendor == MCE_VENDOR_AMD && cpuHas(CPU_MCA_OVERFLOW_RECOVERY),
        .succor = vendor == MCE_VENDOR_AMD && cpuHas(CPU_SUCCOR),
        .signature = cpuid(1, 0).eax,
        .cpu = 0,
        .apicId = initialApicId(),
        .microcode = microcode,
    };
}

// The time for the rate limits: 0 until the clock starts, as the log's own lines show.
static uint64_t now(void) {
    return kernelLog.clock_ns != nullptr ? kernelLog.clock_ns() : 0;
}

// The boot core's; one a core with per-core data (the SMP step).
static struct MceCore bootCore;
static bool started;
static struct TimerEvent pollEvent;

static uint64_t longestInterval(void) {
    return (uint64_t)mceConfig.checkInterval_s * 1'000'000'000;
}

static void armPoll(uint64_t now_ns) {
    timerArm(&pollEvent, mceRoundDeadline(now_ns + bootCore.interval_ns, now_ns, bootCore.cpu.cpu));
}

// Linux's mce_timer_fn: the banks polled, the next interval halved after an error, else doubled.
static void poll(struct TimerEvent *, uint64_t now_ns) {
    unsigned logged = mcePoll(&bootCore, 0);
    bootCore.interval_ns = mceNextInterval(bootCore.interval_ns, logged != 0, longestInterval());
    armPoll(now_ns);
}

static void drain(struct IrqWork *) {
    mceDrain(&bootCore);
}

static struct IrqWork drainWork = {.run = drain};

// Linux's exc_machine_check_kernel: the banks graded on the #MC's own stack; a fatal error printed straight into the
// log, as a panic may write it, then the panic, its call stack from the interrupted code; else the records printed
// by irq work once the #MC has returned.
static void machineCheck(struct InterruptFrame *frame) {
    struct MceRegisters registers = {.ip = frame->rip, .cs = (uint16_t)frame->cs, .tsc = cpuReadTsc()};
    struct McePanic verdict;
    if (!mceHandle(&bootCore, &registers, &verdict)) {
        logPanicMode(&kernelLog);
        mcePanicReport(&bootCore, &verdict, &kernelLog);
        panicFrom(frame->rbp, "%s", verdict.message);
    }
    if (mcePending(&bootCore)) {
        irqWorkQueue(&drainWork);
    }
}

void mceStart(void) {
    bootCore = (struct MceCore){
        .ops = &CPU_OPS,
        .cpu = readCpu(),
        .config = &mceConfig,
        .log = &kernelLog,
        .clock_ns = now,
        .symbols = panicCurrentSetup()->symbols,
    };
    exceptionsSetMachineCheck(machineCheck);
    started = mceStartCore(&bootCore);
}

void mceStartPolling(void) {
    if (!started || mceConfig.ignoreCe || mceConfig.checkInterval_s == 0) {
        return;
    }
    pollEvent = (struct TimerEvent){.expire = poll};
    armPoll(clockNow());
}

uint64_t mceExceptions(void) {
    return __atomic_load_n(&bootCore.exceptions, __ATOMIC_RELAXED);
}

uint64_t mceLogged(void) {
    return bootCore.logged;
}
