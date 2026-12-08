#include "time/kernel_clock.h"

#include "arch/cpu.h"
#include "arch/io.h"
#include "lib/wide.h"
#define LOG_PREFIX "tsc: "
#include "log/log.h"
#include "log/panic.h"
#include "time/clock_choice.h"
#include "time/clock_page.h"
#include "time/counter.h"
#include "time/kernel_timer.h"
#include "time/pm_timer.h"
#include "time/tsc.h"

static const char *const TSC_CHOICES[] = {"auto", "reliable", "unstable"};
enum { TSC_AUTO, TSC_RELIABLE, TSC_UNSTABLE };
static int tscChoice;
// Linux's clocksource= names; auto, the default, is ours: the best rated.
static const char *const CLOCKSOURCE_CHOICES[] = {"auto", "tsc", "hpet", "acpi_pm"};
static const enum ClockSource CLOCKSOURCES[] = {CLOCK_NONE, CLOCK_TSC, CLOCK_HPET, CLOCK_PM_TIMER};
static int clocksourceChoice;
static const struct Setting CLOCK_SETTINGS[] = {
    {.name = "tsc",
     .type = SETTING_CHOICE,
     .variable = &tscChoice,
     .choices = TSC_CHOICES,
     .choiceCount = sizeof(TSC_CHOICES) / sizeof(TSC_CHOICES[0])},
    {.name = "clocksource",
     .type = SETTING_CHOICE,
     .variable = &clocksourceChoice,
     .choices = CLOCKSOURCE_CHOICES,
     .choiceCount = sizeof(CLOCKSOURCE_CHOICES) / sizeof(CLOCKSOURCE_CHOICES[0])},
};
const struct SettingsTable clockSettings = SETTINGS_TABLE(CLOCK_SETTINGS);

// Linux's boot calibration: three windows, 10 ms each, 50 ms under a hypervisor, whose reads stall more.
static constexpr unsigned CALIBRATION_WINDOWS = 3;
static constexpr uint32_t CALIBRATION_WINDOW_MS = 10;
static constexpr uint32_t CALIBRATION_WINDOW_MS_VIRTUAL = 50;
// CPUID 0x16's base clock further than this from the rate found is logged: 1 part in 100.
static constexpr uint64_t BASE_CLOCK_TOLERANCE = 100;

// AMD's registers Linux checks (arch/x86/kernel/cpu/amd.c): DE_CFG's bit making lfence dispatch-serializing, and
// HWCR's TscFreqSel, without which the TSC does not count at the P0 frequency.
static constexpr uint32_t MSR_AMD_DE_CFG = 0xc0011029;
static constexpr uint64_t DE_CFG_LFENCE_SERIALIZE = 1ull << 1;
static constexpr uint32_t MSR_AMD_HWCR = 0xc0010015;
static constexpr uint64_t HWCR_TSC_FREQ_SEL = 1ull << 24;

static uint64_t readTsc(void *) {
    return cpuReadTsc();
}

static uint64_t readPmTimer(void *context) {
    return portReadLong((uint16_t)(uintptr_t)context);
}

struct ClockPage kernelClockPage = {.onTsc = true};
static struct Clock *const kernelClock = &kernelClockPage.clock;
static uint64_t bootCycles;
// The TSC as a clock on another counter read 0.
static uint64_t counterStartTsc;
// The clock's counter: the TSC, read straight by rdtsc (no call through a pointer on the common path), else the HPET
// or the PM timer, read and stretched to 64 bits. Set once by clockStart, before any other core runs, as is
// kernelClockPage.onTsc.
static struct ClockCounter tscCounter = {.name = "tsc", .title = "the TSC", .read = readTsc, .mask = UINT64_MAX};
static const struct ClockCounter *clockCounter = &tscCounter;
static struct CounterStretch stretch;
// What CPUID said and where the rate came from, for the timer and the refinement.
static struct TscCpuid bootCpuid;
static enum TscRateSource rateSource;
// The measure's reference and windows, for the refinement: reference nullptr without one.
static struct TscCalibration calibration;
// The PM timer once it passed Linux's check; hz 0 without one.
static struct ClockCounter pmTimer;

// Linux's tsc_refine_calibration_work: a second after its first reference, the rate measured over that second.
static constexpr uint64_t REFINE_AFTER_NS = NS_PER_SECOND;

// The boot core's TSC_ADJUST as firmware left it, before it was forced to 0; logged once the log has a clock.
static int64_t firmwareTscAdjust;

// Linux's tsc_sanitize_first_cpu: the boot core's TSC_ADJUST forced to 0, before the TSC is first read, so the
// clock's start and every later read count from the same TSC.
void clockMarkBoot(void) {
    if (cpuHas(CPU_TSC_ADJUST)) {
        firmwareTscAdjust = (int64_t)cpuReadMsr(MSR_TSC_ADJUST);
        if (firmwareTscAdjust != 0) {
            cpuWriteMsr(MSR_TSC_ADJUST, 0);
        }
    }
    bootCycles = cpuReadTsc();
}

// The warp test checks the cores' TSCs agree as a clock; off the TSC there is nothing for it to protect.
bool clockTscReliable(void) {
    return tscChoice == TSC_RELIABLE || !kernelClockPage.onTsc;
}

bool clockOnTsc(void) {
    return kernelClockPage.onTsc;
}

const char *clockTitle(void) {
    return clockCounter->title;
}

uint64_t clockCyclesNow(void) {
    return kernelClockPage.onTsc ? cpuReadTsc() : counterRead(&stretch, clockCounter);
}

uint64_t clockNow(void) {
    return clockRead(kernelClock, clockCyclesNow());
}

// Off the TSC its rate was never measured, and may change; the average is as right as a count of its cycles can be.
uint64_t clockTscSpan(uint64_t cycles) {
    if (kernelClockPage.onTsc) {
        struct ClockBase base = clockReadBase(kernelClock);
        return clockSpan(&base, cycles);
    }
    uint64_t passed = cpuReadTsc() - counterStartTsc;
    return wideDivide((unsigned __int128)cycles * clockNow(), passed);
}

uint64_t clockCyclesAt(uint64_t ns) {
    return clockCycles(kernelClock, ns);
}

uint64_t clockHz(void) {
    return __atomic_load_n(&kernelClock->hz, __ATOMIC_RELAXED);
}

const struct TscCpuid *clockCpuid(void) {
    return &bootCpuid;
}

static struct TscCpuid readCpuid(void) {
    struct TscCpuid result = {.invariant = cpuHas(CPU_INVARIANT_TSC)};
    uint32_t highest = cpuid(0, 0).eax;
    if (highest >= 0x15) {
        struct CpuidResult ratio = cpuid(0x15, 0);
        result.ratioDenominator = ratio.eax;
        result.ratioNumerator = ratio.ebx;
        result.crystalHz = ratio.ecx;
    }
    if (highest >= 0x16) {
        result.baseMhz = cpuid(0x16, 0).eax & 0xffff;
    }
    if (cpuHas(CPU_HYPERVISOR) && cpuid(0x40000000, 0).eax >= 0x40000010) {
        struct CpuidResult rates = cpuid(0x40000010, 0);
        result.hypervisorKhz = rates.eax;
        result.hypervisorApicKhz = rates.ebx;
    }
    return result;
}

// Linux's init_amd and bsp_init_amd, on family 10h and later; not under a hypervisor, which may fault the MSRs.
static void checkAmd(bool invariant) {
    if (!cpuIsAmd() || cpuFamily() < 0x10 || cpuHas(CPU_HYPERVISOR)) {
        return;
    }
    uint64_t deCfg = cpuReadMsr(MSR_AMD_DE_CFG);
    if ((deCfg & DE_CFG_LFENCE_SERIALIZE) == 0) {
        cpuWriteMsr(MSR_AMD_DE_CFG, deCfg | DE_CFG_LFENCE_SERIALIZE);
    }
    if (invariant && cpuFamily() > 0x10 && (cpuReadMsr(MSR_AMD_HWCR) & HWCR_TSC_FREQ_SEL) == 0) {
        logWarning("[Firmware Bug]: TSC doesn't count with P0 frequency!");
    }
}

// The FADT's PM timer, used only once it passes Linux's check, as Linux registers acpi_pm only then. The FADT's
// 32-bit flag gives 32 bits where Linux masks every PM timer to 24: a wrap every 20 minutes rather than 4.7 s, so a
// clock on it wakes the machine every 10 minutes, not every 2.3 s.
static const struct ClockCounter *startPmTimer(const struct ClockStartup *startup) {
    if (startup->pmTimerPort == 0 || startup->pmTimerPort > UINT16_MAX) {
        return nullptr;
    }
    pmTimer = (struct ClockCounter){
        .name = "acpi_pm",
        .title = "the PM timer",
        .read = readPmTimer,
        .context = (void *)(uintptr_t)startup->pmTimerPort,
        .mask = startup->pmTimer32 ? UINT32_MAX : PM_TIMER_MASK_24,
        .hz = PM_TIMER_HZ,
    };
    if (pmTimerCheck(&pmTimer) != 0) {
        pmTimer = (struct ClockCounter){};
        return nullptr;
    }
    return &pmTimer;
}

// The reference kept for the refinement, its windows for the boot's measure.
static uint64_t measure(const struct ClockCounter *reference, uint32_t window_ms) {
    calibration = (struct TscCalibration){
        .readTsc = readTsc,
        .reference = reference,
        .windowTicks = reference->hz * window_ms / 1000,
        .windows = CALIBRATION_WINDOWS,
    };
    return tscCalibrate(&calibration);
}

static uint32_t windowLength_ms(void) {
    return cpuHas(CPU_HYPERVISOR) ? CALIBRATION_WINDOW_MS_VIRTUAL : CALIBRATION_WINDOW_MS;
}

// The most exact rate the machine gives, then a measure against the reference (Linux's pit_hpet_ptimer_calibrate_cpu:
// the HPET, else the PM timer), then the base clock's.
static struct TscRate findRate(const struct ClockCounter *hpet, const struct ClockCounter *pm,
                               const struct TscCpuid *cpuid) {
    struct TscRate rate = tscExactRate(cpuid);
    const struct ClockCounter *reference = hpet != nullptr ? hpet : pm;
    if (rate.source == TSC_RATE_NONE && reference != nullptr) {
        rate = (struct TscRate){
            .hz = measure(reference, windowLength_ms()),
            .source = reference == hpet ? TSC_RATE_HPET : TSC_RATE_PM_TIMER,
        };
    }
    if (rate.hz == 0) {
        rate = tscBaseClockRate(cpuid);
    }
    if (rate.hz == 0) {
        panic("no way to know the TSC's rate: no CPUID leaf gives it and no HPET or PM timer measures it");
    }
    return rate;
}

static const char *const RATE_SOURCES[] = {
    [TSC_RATE_HYPERVISOR] = "the hypervisor's CPUID leaf 0x40000010",
    [TSC_RATE_CRYSTAL] = "CPUID 0x15's crystal",
    [TSC_RATE_HPET] = "the HPET",
    [TSC_RATE_PM_TIMER] = "the PM timer",
    [TSC_RATE_BASE_CLOCK] = "CPUID 0x16's base clock, nominal",
};

// The rate and where it came from; CPUID 0x16's base clock too when it is more than 1% off, as a check.
static void logRate(struct TscRate rate, const struct TscCpuid *cpuid) {
    logInfo("Detected %llu.%03llu MHz TSC, from %s", (unsigned long long)(rate.hz / 1'000'000),
            (unsigned long long)(rate.hz / 1000 % 1000), RATE_SOURCES[rate.source]);
    if (rate.source == TSC_RATE_HPET || rate.source == TSC_RATE_PM_TIMER) {
        logInfo("calibrated over the lowest of %u windows of %u ms", CALIBRATION_WINDOWS, (unsigned)windowLength_ms());
    }
    uint64_t base = cpuid->baseMhz * 1'000'000ull;
    uint64_t difference = base > rate.hz ? base - rate.hz : rate.hz - base;
    if (base != 0 && difference > rate.hz / BASE_CLOCK_TOLERANCE) {
        logWarning("CPUID 0x16 names a %u MHz base clock", (unsigned)cpuid->baseMhz);
    }
}

// The TSC as the clock: time 0 at the kernel's entry.
static void startOnTsc(const struct ClockCounter *hpet, const struct ClockCounter *pm) {
    struct TscRate rate = findRate(hpet, pm, &bootCpuid);
    rateSource = rate.source;
    tscCounter.hz = rate.hz;
    clockSetRate(kernelClock, bootCycles, rate.hz);
    kernelLog.clock_ns = clockNow;
    if (!bootCpuid.invariant) {
        logWarning("not invariant; trusted, as tsc=reliable says");
    }
    logRate(rate, &bootCpuid);
}

// Another counter as the clock: time 0 at its first read, as its count from the kernel's entry is not known.
static void startOnCounter(const struct ClockCounter *counter) {
    kernelClockPage.onTsc = false;
    clockCounter = counter;
    clockSetRate(kernelClock, counterRead(&stretch, counter), counter->hz);
    counterStartTsc = cpuReadTsc();
    kernelLog.clock_ns = clockNow;
}

// Linux's words for an untrusted TSC asked for; ours for a counter the machine lacks, where Linux says nothing.
static void logAskedRefused(enum ClockSource asked) {
    const char *name = CLOCKSOURCE_CHOICES[clocksourceChoice];
    if (asked == CLOCK_TSC) {
        // clang-format off
        logWriteTo(&kernelLog, LOG_WARNING,
                   "clocksource: Override clocksource %s is unstable and not HRT compatible - cannot switch while "
                   "in HRT/NOHZ mode", name);
        // clang-format on
        return;
    }
    logWriteTo(&kernelLog, LOG_WARNING, "clocksource: Override clocksource %s is not available", name);
}

// The clock goes to the log before the rate's lines, so they carry the time too.
void clockStart(const struct ClockStartup *startup) {
    bootCpuid = readCpuid();
    checkAmd(bootCpuid.invariant);
    bool tscTrusted = (bootCpuid.invariant || tscChoice == TSC_RELIABLE) && tscChoice != TSC_UNSTABLE;
    const struct ClockCounter *pm = startPmTimer(startup);
    const struct ClockChoiceFacts facts = {
        .tscTrusted = tscTrusted,
        .hpet = startup->hpet != nullptr,
        .pmTimer = pm != nullptr,
        .asked = CLOCKSOURCES[clocksourceChoice],
    };
    struct ClockChoice choice = clockChoose(&facts);
    if (choice.source == CLOCK_NONE) {
        // clang-format off
        panic("no clock: the TSC is not invariant (tsc=reliable trusts it) or tsc=unstable, and there is no HPET "
              "or PM timer");
        // clang-format on
    }
    if (choice.source == CLOCK_TSC) {
        startOnTsc(startup->hpet, pm);
    } else {
        startOnCounter(choice.source == CLOCK_HPET ? startup->hpet : pm);
    }
    if (tscChoice == TSC_UNSTABLE) {
        logWarning("not the clock: tsc=unstable");
    } else if (!tscTrusted) {
        logWarning("not invariant, so not the clock (tsc=reliable trusts it)");
    }
    if (choice.askedRefused) {
        logAskedRefused(facts.asked);
    }
    logWriteTo(&kernelLog, LOG_INFO, "clocksource: Switched to clocksource %s", clockCounter->name);
    if (firmwareTscAdjust != 0) {
        logWriteTo(&kernelLog, LOG_WARNING, "[Firmware Bug]: TSC ADJUST: CPU0: %lld force to 0",
                   (long long)firmwareTscAdjust);
    }
}

static struct TimerEvent refineEvent;
static struct TscReference refineStart;
static bool refineStarted;

// The first run takes the start reference and comes back a second later, as Linux's; a stalled end starts over.
static void refine(struct TimerEvent *event, uint64_t nowNs) {
    if (!refineStarted) {
        refineStarted = tscReadReference(&calibration, &refineStart);
        timerArm(event, nowNs + REFINE_AFTER_NS);
        return;
    }
    struct TscReference end;
    if (!tscReadReference(&calibration, &end)) {
        refineStarted = false;
        timerArm(event, nowNs);
        return;
    }
    uint64_t hz = tscRateBetween(&refineStart, &end, calibration.reference);
    uint64_t oldHz = clockHz();
    // Linux keeps the boot's rate without a word; we say so, as the boot's rate was then wrong by over 1%.
    if (!tscRefinementAccepted(oldHz, hz)) {
        logWarning("refined calibration %llu.%03llu MHz is more than 1%% from %llu.%03llu MHz; kept the boot's",
                   (unsigned long long)(hz / 1'000'000), (unsigned long long)(hz / 1000 % 1000),
                   (unsigned long long)(oldHz / 1'000'000), (unsigned long long)(oldHz / 1000 % 1000));
        return;
    }
    tscCounter.hz = hz;
    clockSetRate(kernelClock, end.tsc, hz);
    logInfo("Refined TSC clocksource calibration: %llu.%03llu MHz", (unsigned long long)(hz / 1'000'000),
            (unsigned long long)(hz / 1000 % 1000));
}

static struct TimerEvent stretchEvent;

// A narrow counter read each half wrap, so the stretch's last value is never a whole wrap old, even when idle.
static void keepStretch(struct TimerEvent *event, uint64_t nowNs) {
    counterRead(&stretch, clockCounter);
    timerArm(event, nowNs + counterHalfWrap_ns(clockCounter));
}

void clockStartTimers(void) {
    if (!kernelClockPage.onTsc && counterHalfWrap_ns(clockCounter) != 0) {
        stretchEvent = (struct TimerEvent){.expire = keepStretch};
        timerArm(&stretchEvent, clockNow() + counterHalfWrap_ns(clockCounter));
    }
    if (rateSource != TSC_RATE_HPET && rateSource != TSC_RATE_PM_TIMER) {
        return;
    }
    calibration.tscHz = tscCounter.hz;
    refineEvent = (struct TimerEvent){.expire = refine};
    timerArm(&refineEvent, clockNow());
}
