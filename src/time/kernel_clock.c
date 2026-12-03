#include "time/kernel_clock.h"

#include "arch/cpu.h"
#include "arch/io.h"
#define LOG_PREFIX "tsc: "
#include "log/log.h"
#include "log/panic.h"
#include "time/clock.h"
#include "time/counter.h"
#include "time/kernel_timer.h"
#include "time/tsc.h"

static const char *const TSC_CHOICES[] = {"auto", "reliable"};
enum { TSC_AUTO, TSC_RELIABLE };
static int tscChoice;
static const struct Setting CLOCK_SETTINGS[] = {
    {.name = "tsc",
     .type = SETTING_CHOICE,
     .variable = &tscChoice,
     .choices = TSC_CHOICES,
     .choiceCount = sizeof(TSC_CHOICES) / sizeof(TSC_CHOICES[0])},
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

static struct Clock kernelClock;
static uint64_t bootCycles;
// What CPUID said and where the rate came from, for the timer and the refinement.
static struct TscCpuid bootCpuid;
static enum TscRateSource rateSource;
// The measure's reference and windows, for the refinement: reference nullptr without one.
static struct TscCalibration calibration;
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

bool clockTscReliable(void) {
    return tscChoice == TSC_RELIABLE;
}

uint64_t clockNow(void) {
    return clockRead(&kernelClock, cpuReadTsc());
}

uint64_t clockTscAt(uint64_t ns) {
    return clockCycles(&kernelClock, ns);
}

uint64_t clockHz(void) {
    return __atomic_load_n(&kernelClock.hz, __ATOMIC_RELAXED);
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

static uint64_t readTsc(void *) {
    return cpuReadTsc();
}

static uint64_t readPmTimer(void *context) {
    return portReadLong((uint16_t)(uintptr_t)context);
}

// Linux's pit_hpet_ptimer_calibrate_cpu: the HPET when there is one, else the PM timer; nullptr for neither.
static const struct ClockCounter *chooseReference(const struct ClockStartup *startup) {
    if (startup->hpet != nullptr) {
        return startup->hpet;
    }
    if (startup->pmTimerPort == 0 || startup->pmTimerPort > UINT16_MAX) {
        return nullptr;
    }
    pmTimer = (struct ClockCounter){
        .name = "acpi_pm",
        .read = readPmTimer,
        .context = (void *)(uintptr_t)startup->pmTimerPort,
        .mask = startup->pmTimer32 ? UINT32_MAX : PM_TIMER_MASK_24,
        .hz = PM_TIMER_HZ,
    };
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

// The most exact rate the machine gives, then the PM timer's, then the base clock's.
static struct TscRate findRate(const struct ClockStartup *startup, const struct TscCpuid *cpuid) {
    struct TscRate rate = tscExactRate(cpuid);
    const struct ClockCounter *reference = chooseReference(startup);
    if (rate.source == TSC_RATE_NONE && reference != nullptr) {
        rate = (struct TscRate){
            .hz = measure(reference, windowLength_ms()),
            .source = reference == startup->hpet ? TSC_RATE_HPET : TSC_RATE_PM_TIMER,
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

// The clock goes to the log before the rate's lines, so they carry the time too.
void clockStart(const struct ClockStartup *startup) {
    bootCpuid = readCpuid();
    if (!bootCpuid.invariant && tscChoice != TSC_RELIABLE) {
        panic("the TSC is not invariant, so it cannot be the clock (tsc=reliable trusts it)");
    }
    checkAmd(bootCpuid.invariant);
    struct TscRate rate = findRate(startup, &bootCpuid);
    rateSource = rate.source;
    clockSetRate(&kernelClock, bootCycles, rate.hz);
    kernelLog.clock_ns = clockNow;
    if (!bootCpuid.invariant) {
        logWarning("not invariant; trusted, as tsc=reliable says");
    }
    if (firmwareTscAdjust != 0) {
        logWriteTo(&kernelLog, LOG_WARNING, "[Firmware Bug]: TSC ADJUST: CPU0: %lld force to 0",
                   (long long)firmwareTscAdjust);
    }
    logRate(rate, &bootCpuid);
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
    clockSetRate(&kernelClock, end.tsc, hz);
    logInfo("Refined TSC clocksource calibration: %llu.%03llu MHz", (unsigned long long)(hz / 1'000'000),
            (unsigned long long)(hz / 1000 % 1000));
}

void clockStartRefinement(void) {
    if (rateSource != TSC_RATE_HPET && rateSource != TSC_RATE_PM_TIMER) {
        return;
    }
    refineEvent = (struct TimerEvent){.expire = refine};
    timerArm(&refineEvent, clockNow());
}
