#include "time/kernel_timer.h"

#include "arch/apic.h"
#include "arch/cpu.h"
#include "arch/interrupt_flag.h"
#include "arch/per_core.h"
#include "irq/apic.h"
#include "irq/lines.h"
#include "irq/vectors.h"
#include "log/log.h"
#include "log/panic.h"
#include "mm/slab.h"
#include "time/broadcast.h"
#include "time/clock.h"
#include "time/kernel_clock.h"
#include "time/kernel_hpet.h"
#include "time/pit.h"
#include "time/timer_device.h"

// The APIC timer is measured over 30 ms of the clock's counter, the boot's three calibration windows: a bracket of up
// to 31 µs of the TSC (or 50 µs of a slower counter) at each end, its middle taken, is then at most 0.1% off, and in
// practice a few hundred cycles, parts per million.
static constexpr uint64_t APIC_MEASURE_MS = 30;
// The boot's check: an event this far ahead, given this long past its time to fire.
static constexpr uint64_t CHECK_AHEAD_NS = 1'000'000;
// Only a dead timer should reach it: real time, and a busy host may stop QEMU for a while.
static constexpr uint64_t CHECK_GRACE_NS = 10'000'000'000;

// Each core's queue, on its own APIC's timer.
PER_CORE static struct TimerQueue thisCoreQueue;
static uint64_t apicCountsPerCycle;

// The deadline in TSC cycles, rounded up so the interrupt never comes before the clock reads it. Only on the TSC clock.
static void programDeadline(void *, uint64_t deadlineNs) {
    cpuWriteMsr(MSR_TSC_DEADLINE, clockCyclesAt(deadlineNs));
}

// Writing 0 disarms. Linux also masks the LVT (AMD erratum 411 and some Intel CPUs firing anyway); a stray interrupt
// here finds nothing due and does nothing, so the mask's extra writes are saved.
static void stopDeadline(void *) {
    cpuWriteMsr(MSR_TSC_DEADLINE, 0);
}

static void programOneShot(void *, uint64_t deadlineNs) {
    uint64_t target = clockCyclesAt(deadlineNs);
    uint64_t now = clockCyclesNow();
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

// The TSC deadline counts in TSC cycles, which map to time only when the TSC is the clock.
static struct TimerFacts readFacts(void) {
    struct TimerFacts facts = {
        .tscDeadline = cpuHas(CPU_TSC_DEADLINE) && clockOnTsc(),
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

static uint64_t readCycles(void *) {
    return clockCyclesNow();
}

static uint32_t readCount(void *) {
    return apicRead(apicThisCore(), APIC_TIMER_CURRENT);
}

static const char *const APIC_MEASURE_FAILURES[] = {
    [APIC_MEASURE_START_STALLED] = "each read at the window's start took too long",
    [APIC_MEASURE_END_STALLED] = "each read at the window's end took too long",
    [APIC_MEASURE_NO_COUNT] = "the timer stopped or ran out",
};

// Masked, counting down from its largest count, against the clock's counter. Linux turns the timer off when its
// measure fails and uses another: so do we, the shared timer. 0 when it failed.
static uint64_t measureApicTimer(void) {
    const struct Apic *apic = apicThisCore();
    apicTimerSetUp(apic, APIC_TIMER_ONE_SHOT, true);
    apicWrite(apic, APIC_TIMER_INITIAL, UINT32_MAX);
    const struct ApicTimerCalibration calibration = {
        .readCycles = readCycles,
        .readCount = readCount,
        .windowCycles = clockHz() / 1000 * APIC_MEASURE_MS,
        .bracketMost =
            clockOnTsc() ? tscReferenceMostCycles(clockHz()) : clockHz() * APIC_BRACKET_MOST_NS / NS_PER_SECOND,
    };
    struct ApicTimerMeasurement measured = apicTimerMeasure(&calibration);
    apicWrite(apic, APIC_TIMER_INITIAL, 0);
    if (measured.failure != APIC_MEASURE_DONE) {
        logError("APIC: timer: its rate could not be measured against %s in %u tries: %s", clockTitle(),
                 APIC_MEASURE_TRIES, APIC_MEASURE_FAILURES[measured.failure]);
        return 0;
    }
    return measured.countsPerCycle;
}

static const char *const APIC_TIMER_SOURCES[] = {
    [APIC_TIMER_HYPERVISOR] = "the hypervisor's CPUID leaf 0x40000010",
    [APIC_TIMER_CRYSTAL] = "CPUID 0x15's crystal",
    [APIC_TIMER_MEASURED] = "measured against ",
};

// The boot core's choice, which every other core takes.
enum TimerMode : uint8_t {
    TIMER_DEADLINE,
    TIMER_ONE_SHOT,
    // No core's APIC timer: every core's queue on one shared timer, the HPET's comparator 0.
    TIMER_BROADCAST,
};
static enum TimerMode timerMode;

static void startDeadline(void) {
    apicTimerSetUp(apicThisCore(), APIC_TIMER_TSC_DEADLINE, false);
    timerQueueInit(THIS_CORE_POINTER(thisCoreQueue),
                   (struct TimerDevice){.program = programDeadline, .stop = stopDeadline});
}

// False when the APIC timer's rate is neither given nor measured.
static bool startOneShot(void) {
    struct ApicTimerRate rate = apicTimerExactRate(clockCpuid(), clockHz());
    if (rate.source == APIC_TIMER_NONE) {
        rate = (struct ApicTimerRate){.countsPerCycle = measureApicTimer(), .source = APIC_TIMER_MEASURED};
        if (rate.countsPerCycle == 0) {
            return false;
        }
    }
    apicCountsPerCycle = rate.countsPerCycle;
    uint64_t hz = (uint64_t)((unsigned __int128)rate.countsPerCycle * clockHz() >> APIC_TIMER_SHIFT);
    logInfo("APIC: timer: one-shot, divide by 1, %llu.%03llu MHz, %s%s", (unsigned long long)(hz / 1'000'000),
            (unsigned long long)(hz / 1000 % 1000), APIC_TIMER_SOURCES[rate.source],
            rate.source == APIC_TIMER_MEASURED ? clockTitle() : "");
    apicTimerSetUp(apicThisCore(), APIC_TIMER_ONE_SHOT, false);
    timerQueueInit(THIS_CORE_POINTER(thisCoreQueue),
                   (struct TimerDevice){.program = programOneShot, .stop = stopOneShot});
    return true;
}

// The shared timer (time/broadcast.h): each core's slot, the HPET behind them, IRQ 0's line, each core's APIC ID for
// its wake-up.
static struct Broadcast broadcast;
static struct IrqLine broadcastLine;
static uint32_t (*broadcastApicId)(unsigned core);

static void programBroadcast(void *, uint64_t deadlineNs) {
    broadcastSet(&broadcast, thisCoreNumber(), deadlineNs);
}

static void stopBroadcast(void *) {
    broadcastSet(&broadcast, thisCoreNumber(), TIMER_DISARMED);
}

static uint64_t waitUntil(uint64_t deadlineNs) {
    uint64_t now = clockNow();
    return deadlineNs > now ? deadlineNs - now : 0;
}

static void armHpet(void *, uint64_t deadlineNs) {
    hpetKernelEventArm(waitUntil(deadlineNs));
}

static void stopHpet(void *) {
    hpetKernelEventStop();
}

static struct PitEvent pit;

static void armPit(void *, uint64_t deadlineNs) {
    pitEventArm(&pit, waitUntil(deadlineNs));
}

static void stopPit(void *) {
    pitEventStop(&pit);
}

// Linux's lapic_timer_broadcast: the due core's own timer vector, so its handler runs as if its timer had fired.
static void wakeCore(void *, unsigned core) {
    apicSendIpi(broadcastApicId(core), VECTOR_LOCAL_TIMER);
}

// IRQ 0, Linux's timer_interrupt then tick_handle_oneshot_broadcast: the others woken under the lock, this core's
// own queue run after it is let go, as its next deadline takes it again.
static void broadcastInterrupt(struct InterruptFrame *) {
    irqLineEnd(&broadcastLine);
    uint64_t now = clockNow();
    if (broadcastExpire(&broadcast, thisCoreNumber(), now)) {
        timerQueueExpire(THIS_CORE_POINTER(thisCoreQueue), now);
    }
}

// This core's APIC timer masked, as Linux's dummy: only the wake-up's IPI comes on its vector.
static void startBroadcastCore(void) {
    apicTimerSetUp(apicThisCore(), APIC_TIMER_ONE_SHOT, true);
    timerQueueInit(THIS_CORE_POINTER(thisCoreQueue),
                   (struct TimerDevice){.program = programBroadcast, .stop = stopBroadcast});
}

static void checkTimer(const char *name);

// The HPET's comparator 0 when it has a legacy route, else the PIT, as Linux's hpet_time_init; the PIT stopped
// first, as firmware may leave it ticking. A machine without a PIT fails the boot's check.
static void startBroadcast(const struct TimerCores *cores) {
    bool onHpet = hpetKernelEventStart();
    struct BroadcastOps ops = {.program = armHpet, .stop = stopHpet, .send = wakeCore};
    if (!onHpet) {
        ops = (struct BroadcastOps){.program = armPit, .stop = stopPit, .send = wakeCore};
        pitEventStop(&pit);
    }
    // Without the cores' room (possible 0), the boot core alone, which is never sent to.
    unsigned possible = cores->possible == 0 ? 1 : cores->possible;
    uint64_t *deadlines = kzalloc(possible * sizeof(uint64_t), GFP_KERNEL);
    if (deadlines == nullptr) {
        panic("timer: no memory for %u cores' deadlines", possible);
    }
    broadcastInit(&broadcast, deadlines, possible, ops);
    broadcastApicId = cores->apicId;
    int error = irqLineTakeIsa(0, broadcastInterrupt, &broadcastLine);
    if (error != 0) {
        panic("timer: IRQ 0 not taken (error %d)", error);
    }
    timerMode = TIMER_BROADCAST;
    startBroadcastCore();
    irqLineMask(&broadcastLine, false);
    logInfo("timer: every core's events on %s, IRQ 0 on CPU %zu's vector %#x; others woken by %#x",
            onHpet ? "the HPET's comparator 0" : "the PIT, a wait at most 27 ms", broadcastLine.core,
            (unsigned)broadcastLine.vector, (unsigned)VECTOR_LOCAL_TIMER);
    // Linux's clockevent names.
    checkTimer(onHpet ? "hpet" : "pit");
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
    unsigned vector = timerMode == TIMER_BROADCAST ? broadcastLine.vector : VECTOR_LOCAL_TIMER;
    logInfo("timer: %s on vector %#x; an event 1 ms ahead fired %llu us after its time", name, vector,
            (unsigned long long)((checkFiredNs - deadline) / NS_PER_US));
}

void timerStart(const struct TimerCores *cores) {
    struct TimerFacts facts = readFacts();
    struct TimerChoice choice = timerChoose(&facts);
    if (choice.microcodeNeeded != 0) {
        logError(
            "[Firmware Bug]: TSC_DEADLINE disabled due to Errata; please update microcode to version: 0x%x (or " "later" ")",
            (unsigned)choice.microcodeNeeded);
    }
    irqSetHandler(VECTOR_LOCAL_TIMER, timerInterrupt);
    if (apicTimerDisabled()) {
        // Linux's setup_boot_APIC_clock, before it looks at the TSC deadline.
        logInfo("Disabling APIC timer");
        startBroadcast(cores);
        return;
    }
    if (choice.tscDeadline) {
        logInfo("TSC deadline timer available");
        timerMode = TIMER_DEADLINE;
        startDeadline();
        checkTimer("lapic-deadline");
        return;
    }
    if (!startOneShot()) {
        startBroadcast(cores);
        return;
    }
    timerMode = TIMER_ONE_SHOT;
    checkTimer("lapic");
}

void timerStartCore(void) {
    switch (timerMode) {
    case TIMER_DEADLINE:
        startDeadline();
        return;
    case TIMER_BROADCAST:
        startBroadcastCore();
        return;
    case TIMER_ONE_SHOT:
        apicTimerSetUp(apicThisCore(), APIC_TIMER_ONE_SHOT, false);
        timerQueueInit(THIS_CORE_POINTER(thisCoreQueue),
                       (struct TimerDevice){.program = programOneShot, .stop = stopOneShot});
        return;
    }
}
