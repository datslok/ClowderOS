#include "mce/kernel_mce.h"

#include "arch/cpu.h"
#include "arch/interrupt_flag.h"
#include "arch/per_core.h"
#include "irq/apic.h"
#include "irq/exceptions.h"
#include "irq/vectors.h"
#include "irq/work.h"
#include "lib/bitmap.h"
#include "log/log.h"
#include "log/panic.h"
#include "mce/mce.h"
#include "mm/slab.h"
#include "smp/cores.h"
#include "smp/kernel_stop.h"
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

// This core's APIC: by MSR in x2APIC mode (AMD's extended LVT too, MSRs 0x850-0x853: AMD's APM vol. 2, table 16-6),
// else its page.
static uint32_t apicReadOp(void *, uint32_t reg) {
    return apicRead(apicThisCore(), (enum ApicRegister)reg);
}

static void apicWriteOp(void *, uint32_t reg, uint32_t value) {
    apicWrite(apicThisCore(), (enum ApicRegister)reg, value);
}

static uint64_t readTsc(void *) {
    return cpuReadTsc();
}

static const struct MceOps CPU_OPS = {.read = readMsr,
                                      .write = writeMsr,
                                      .enable = enable,
                                      .apicRead = apicReadOp,
                                      .apicWrite = apicWriteOp,
                                      .readTsc = readTsc};
static struct MceShared shared;

// Every core's banks by number, for the Monarch (possible of them, each set as its core starts); nullptr without room.
static struct MceCore **cores;

static struct MceCore *coreNumbered(unsigned number) {
    return __atomic_load_n(&cores[number], __ATOMIC_ACQUIRE);
}

// Online as the stop of the cores sees it (smp/kernel_stop.h): the boot core alone before the others start.
static bool online(unsigned number) {
    struct SmpCoresKnown known = smpCoresKnown();
    if (known.possible == 0) {
        return number == 0;
    }
    return bitmapTest(known.online, number);
}

static void relax(void) {
    cpuRelax();
}

static const struct MceRendezvousOps RENDEZVOUS_OPS = {
    .core = coreNumbered, .online = online, .onlineCount = smpOnlineCount, .now = clockNow, .relax = relax};
static struct MceRendezvous rendezvous = {.ops = &RENDEZVOUS_OPS};

// Room for the rendezvous, by the boot core before any other starts. Without it each core decides alone, as Linux's
// with monarch_timeout 0.
static void startRendezvous(void) {
    unsigned possible = smpCores.possible;
    cores = kzalloc(possible * sizeof(*cores), GFP_KERNEL);
    rendezvous.missing = kzalloc(bitmapWords(possible) * sizeof(uint64_t), GFP_KERNEL);
    if (cores == nullptr || rendezvous.missing == nullptr) {
        kfree(cores);
        kfree(rendezvous.missing);
        cores = nullptr;
        rendezvous.missing = nullptr;
        return;
    }
    rendezvous.possible = possible;
    mceRendezvousInit(&rendezvous);
}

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
        .cpu = thisCoreNumber(),
        .apicId = initialApicId(),
        .microcode = microcode,
    };
}

// The time for the rate limits: 0 until the clock starts, as the log's own lines show.
static uint64_t now(void) {
    return kernelLog.clock_ns != nullptr ? kernelLog.clock_ns() : 0;
}

// Each core's banks, its poll and the work printing what its #MC logged.
struct MceThisCore {
    struct MceCore core;
    bool started;
    struct TimerEvent poll;
    struct IrqWork drain;
};
PER_CORE static struct MceThisCore thisCore;

static struct MceThisCore *mine(void) {
    return THIS_CORE_POINTER(thisCore);
}

// The poll's timer armed for its next poll, when there is one; only ever earlier, as Linux's __start_timer, so a
// storm's second-long polls start at once.
static void armPoll(struct MceThisCore *core, uint64_t now_ns) {
    uint64_t delay = mcePollDelay(&core->core);
    if (delay == 0) {
        return;
    }
    uint64_t deadline = mceRoundDeadline(now_ns + delay, now_ns, core->core.cpu.cpu);
    if (!core->poll.queued || deadline < core->poll.deadlineNs) {
        timerArm(&core->poll, deadline);
    }
}

// Linux's mce_timer_fn: the banks polled, the next interval halved after an error, else doubled.
static void poll(struct TimerEvent *, uint64_t now_ns) {
    struct MceThisCore *core = mine();
    mcePolled(&core->core, mcePoll(&core->core, 0) != 0);
    armPoll(core, now_ns);
}

// Linux's sysvec_threshold and sysvec_deferred_error: the banks the interrupt covers read; a storm it found starts
// the timer's polls.
static void thresholdInterrupt(struct InterruptFrame *) {
    struct MceThisCore *core = mine();
    if (core->started) {
        mceThresholdInterrupt(&core->core);
        armPoll(core, clockNow());
    }
    apicEoi();
}

static void deferredInterrupt(struct InterruptFrame *) {
    struct MceThisCore *core = mine();
    if (core->started) {
        mceDeferredInterrupt(&core->core);
        armPoll(core, clockNow());
    }
    apicEoi();
}

static void drain(struct IrqWork *) {
    mceDrain(&mine()->core);
}

// Linux's wait_for_panic: interrupts on, so the panicking core's stop vector reaches this one, for 5 s; then this
// core panics too, which only stops it, as another already panics.
static void waitForPanic(void) {
    cpuInterruptsOn();
    uint64_t deadline_ns = clockNow() + MCE_PANIC_WAIT_NS;
    while (clockNow() < deadline_ns) {
        cpuRelax();
    }
}

// Linux's exc_machine_check_kernel: the banks graded on the #MC's own stack; a fatal error printed straight into the
// log, as a panic may write it, then the panic, its call stack from the interrupted code; else the records printed
// by irq work once the #MC has returned. A core whose #MC finds another's panicking waits for that panic first.
static void machineCheck(struct InterruptFrame *frame) {
    struct MceRegisters registers = {.ip = frame->rip, .cs = (uint16_t)frame->cs, .tsc = cpuReadTsc()};
    struct McePanic verdict;
    struct MceThisCore *core = mine();
    if (!mceHandle(&core->core, &registers, &verdict)) {
        if (!verdict.waitForPanic) {
            logPanicMode(&kernelLog);
        }
        mcePanicReport(&core->core, &verdict, &kernelLog);
        if (verdict.waitForPanic) {
            waitForPanic();
        }
        panicFrom(frame->rbp, "%s", verdict.message);
    }
    if (mcePending(&core->core)) {
        irqWorkQueue(&core->drain);
    }
}

void mceStart(void) {
    exceptionsSetMachineCheck(machineCheck);
    irqSetHandler(VECTOR_THRESHOLD, thresholdInterrupt);
    irqSetHandler(VECTOR_DEFERRED_ERROR, deferredInterrupt);
    startRendezvous();
    mceStartThisCore();
}

void mceStartThisCore(void) {
    struct MceThisCore *core = mine();
    core->core = (struct MceCore){
        .ops = &CPU_OPS,
        .cpu = readCpu(),
        .config = &mceConfig,
        .shared = &shared,
        .log = &kernelLog,
        .clock_ns = now,
        .symbols = panicCurrentSetup()->symbols,
        .rendezvous = cores != nullptr ? &rendezvous : nullptr,
    };
    core->drain = (struct IrqWork){.run = drain};
    core->started = mceStartCore(&core->core);
    if (core->started && cores != nullptr) {
        __atomic_store_n(&cores[thisCoreNumber()], &core->core, __ATOMIC_RELEASE);
    }
}

void mceStartPolling(void) {
    struct MceThisCore *core = mine();
    if (!core->started) {
        return;
    }
    core->core.cpu.apicMaxLvt = apicMaxLvt(apicRead(apicThisCore(), APIC_VERSION));
    core->poll = (struct TimerEvent){.expire = poll};
    uint64_t flags = cpuInterruptsSave();
    mceStartInterrupts(&core->core);
    armPoll(core, clockNow());
    cpuInterruptsRestore(flags);
}

uint64_t mceExceptions(void) {
    return __atomic_load_n(&mine()->core.exceptions, __ATOMIC_RELAXED);
}

uint64_t mceLogged(void) {
    return mine()->core.logged;
}
