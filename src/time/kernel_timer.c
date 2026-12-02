#include "time/kernel_timer.h"

#include "arch/apic.h"
#include "arch/cpu.h"
#include "arch/interrupt_flag.h"
#include "arch/per_core.h"
#include "irq/apic.h"
#include "irq/vectors.h"
#include "log/log.h"
#include "log/panic.h"
#include "time/kernel_clock.h"
#include "time/timer_device.h"

// The APIC timer is measured over 30 ms of the TSC, the boot's three PM timer windows: a bracket of up to 50,000
// cycles at each end is then at most 0.17% of it, and in practice a few hundred cycles, parts per million.
static constexpr uint64_t APIC_MEASURE_MS = 30;
// The boot's check: an event this far ahead, given this long past its time to fire.
static constexpr uint64_t CHECK_AHEAD_NS = 1'000'000;
static constexpr uint64_t CHECK_GRACE_NS = 100'000'000;
static constexpr uint64_t NS_PER_US = 1000;

// Each core's queue, on its own APIC's timer.
PER_CORE static struct TimerQueue thisCoreQueue;
static uint64_t apicCountsPerCycle;

// The deadline in TSC cycles, rounded up so the interrupt never comes before the clock reads it.
static void programDeadline(void *, uint64_t deadlineNs) {
    cpuWriteMsr(MSR_TSC_DEADLINE, clockTscAt(deadlineNs));
}

// Writing 0 disarms. Linux also masks the LVT (AMD erratum 411 and some Intel CPUs firing anyway); a stray interrupt
// here finds nothing due and does nothing, so the mask's extra writes are saved.
static void stopDeadline(void *) {
    cpuWriteMsr(MSR_TSC_DEADLINE, 0);
}

static void programOneShot(void *, uint64_t deadlineNs) {
    uint64_t target = clockTscAt(deadlineNs);
    uint64_t now = cpuReadTsc();
    uint32_t count = apicTimerCount(target > now ? target - now : 0, apicCountsPerCycle);
    apicWrite(apicThisCore(), APIC_TIMER_INITIAL, count);
}

static void stopOneShot(void *) {
    apicWrite(apicThisCore(), APIC_TIMER_INITIAL, 0);
}

// Linux's sysvec_apic_timer_interrupt: the EOI first, then the events, interrupts still off.
static void timerInterrupt(struct InterruptFrame *) {
    apicEoi();
    timerQueueExpire(THIS_CORE_POINTER(thisCoreQueue), clockNow());
}

void timerArm(struct TimerEvent *event, uint64_t deadlineNs) {
    uint64_t flags = cpuInterruptsSave();
    timerQueueAdd(THIS_CORE_POINTER(thisCoreQueue), event, deadlineNs);
    cpuInterruptsRestore(flags);
}

void timerDisarm(struct TimerEvent *event) {
    uint64_t flags = cpuInterruptsSave();
    timerQueueRemove(THIS_CORE_POINTER(thisCoreQueue), event);
    cpuInterruptsRestore(flags);
}

static struct TimerFacts readFacts(void) {
    struct TimerFacts facts = {
        .tscDeadline = cpuHas(CPU_TSC_DEADLINE),
        .hypervisor = cpuHas(CPU_HYPERVISOR),
        .intel = cpuIsIntel(),
        .family = cpuFamily(),
        .model = cpuModel(),
        .stepping = cpuStepping(),
    };
    if (facts.intel && !facts.hypervisor) {
        facts.microcode = cpuIntelMicrocode();
    }
    return facts;
}

static uint64_t readTsc(void *) {
    return cpuReadTsc();
}

static uint32_t readCount(void *) {
    return apicRead(apicThisCore(), APIC_TIMER_CURRENT);
}

// Masked, counting down from its largest count, against the TSC.
static uint64_t measureApicTimer(void) {
    const struct Apic *apic = apicThisCore();
    apicTimerSetUp(apic, APIC_TIMER_ONE_SHOT, true);
    apicWrite(apic, APIC_TIMER_INITIAL, UINT32_MAX);
    const struct ApicTimerCalibration calibration = {
        .readTsc = readTsc,
        .readCount = readCount,
        .windowCycles = clockHz() / 1000 * APIC_MEASURE_MS,
    };
    uint64_t rate = apicTimerMeasure(&calibration);
    apicWrite(apic, APIC_TIMER_INITIAL, 0);
    return rate;
}

static const char *const APIC_TIMER_SOURCES[] = {
    [APIC_TIMER_HYPERVISOR] = "the hypervisor's CPUID leaf 0x40000010",
    [APIC_TIMER_CRYSTAL] = "CPUID 0x15's crystal",
    [APIC_TIMER_MEASURED] = "measured against the TSC",
};

// The boot core's choice, which every other core takes.
static bool useDeadline;

static void startDeadline(void) {
    apicTimerSetUp(apicThisCore(), APIC_TIMER_TSC_DEADLINE, false);
    timerQueueInit(THIS_CORE_POINTER(thisCoreQueue),
                   (struct TimerDevice){.program = programDeadline, .stop = stopDeadline});
}

static void startOneShot(void) {
    struct ApicTimerRate rate = apicTimerExactRate(clockCpuid(), clockHz());
    if (rate.source == APIC_TIMER_NONE) {
        rate = (struct ApicTimerRate){.countsPerCycle = measureApicTimer(), .source = APIC_TIMER_MEASURED};
    }
    if (rate.countsPerCycle == 0) {
        panic("APIC: timer: its rate could not be measured against the TSC");
    }
    apicCountsPerCycle = rate.countsPerCycle;
    uint64_t hz = (uint64_t)((unsigned __int128)rate.countsPerCycle * clockHz() >> APIC_TIMER_SHIFT);
    logInfo("APIC: timer: one-shot, divide by 1, %llu.%03llu MHz, %s", (unsigned long long)(hz / 1'000'000),
            (unsigned long long)(hz / 1000 % 1000), APIC_TIMER_SOURCES[rate.source]);
    apicTimerSetUp(apicThisCore(), APIC_TIMER_ONE_SHOT, false);
    timerQueueInit(THIS_CORE_POINTER(thisCoreQueue),
                   (struct TimerDevice){.program = programOneShot, .stop = stopOneShot});
}

static volatile bool checkFired;
static volatile uint64_t checkFiredNs;

static void checkExpire(struct TimerEvent *, uint64_t nowNs) {
    checkFiredNs = nowNs;
    checkFired = true;
}

// Linux's clockevent names: lapic-deadline, lapic.
static void checkTimer(const char *name) {
    static struct TimerEvent event = {.expire = checkExpire};
    uint64_t deadline = clockNow() + CHECK_AHEAD_NS;
    timerArm(&event, deadline);
    cpuInterruptsOn();
    while (!checkFired && clockNow() < deadline + CHECK_GRACE_NS) {
        cpuRelax();
    }
    cpuInterruptsOff();
    if (!checkFired) {
        timerDisarm(&event);
        panic("timer: %s: an event 1 ms ahead never fired", name);
    }
    logInfo("timer: %s on vector %#x; an event 1 ms ahead fired %llu us after its time", name,
            (unsigned)VECTOR_LOCAL_TIMER, (unsigned long long)((checkFiredNs - deadline) / NS_PER_US));
}

void timerStart(void) {
    struct TimerFacts facts = readFacts();
    struct TimerChoice choice = timerChoose(&facts);
    if (choice.microcodeNeeded != 0) {
        logError(
            "[Firmware Bug]: TSC_DEADLINE disabled due to Errata; please update microcode to version: 0x%x (or " "later" ")",
            (unsigned)choice.microcodeNeeded);
    }
    irqSetHandler(VECTOR_LOCAL_TIMER, timerInterrupt);
    useDeadline = choice.tscDeadline;
    if (useDeadline) {
        logInfo("TSC deadline timer available");
        startDeadline();
        checkTimer("lapic-deadline");
        return;
    }
    startOneShot();
    checkTimer("lapic");
}

void timerStartCore(void) {
    if (useDeadline) {
        startDeadline();
        return;
    }
    apicTimerSetUp(apicThisCore(), APIC_TIMER_ONE_SHOT, false);
    timerQueueInit(THIS_CORE_POINTER(thisCoreQueue),
                   (struct TimerDevice){.program = programOneShot, .stop = stopOneShot});
}
