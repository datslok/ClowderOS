#include "time/kernel_clock.h"

#include "arch/cpu.h"
#include "arch/io.h"
#define LOG_PREFIX "tsc: "
#include "log/log.h"
#include "log/panic.h"
#include "time/clock.h"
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

void clockMarkBoot(void) {
    bootCycles = cpuReadTsc();
}

uint64_t clockNow(void) {
    return clockRead(&kernelClock, cpuReadTsc());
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
        result.hypervisorKhz = cpuid(0x40000010, 0).eax;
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

static uint32_t readPmTimer(void *context) {
    return portReadLong((uint16_t)(uintptr_t)context);
}

static uint64_t measure(const struct ClockStartup *startup, uint32_t window_ms) {
    if (startup->pmTimerPort == 0 || startup->pmTimerPort > UINT16_MAX) {
        return 0;
    }
    const struct TscCalibration calibration = {
        .readTsc = readTsc,
        .readPmTimer = readPmTimer,
        .context = (void *)(uintptr_t)startup->pmTimerPort,
        .pmTimerMask = startup->pmTimer32 ? UINT32_MAX : PM_TIMER_MASK_24,
        .windowTicks = PM_TIMER_HZ / 1000 * window_ms,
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
    if (rate.source == TSC_RATE_NONE) {
        rate = (struct TscRate){.hz = measure(startup, windowLength_ms()), .source = TSC_RATE_PM_TIMER};
    }
    if (rate.hz == 0) {
        rate = tscBaseClockRate(cpuid);
    }
    if (rate.hz == 0) {
        panic("no way to know the TSC's rate: no CPUID leaf gives it and no PM timer measures it");
    }
    return rate;
}

static const char *const RATE_SOURCES[] = {
    [TSC_RATE_HYPERVISOR] = "the hypervisor's CPUID leaf 0x40000010",
    [TSC_RATE_CRYSTAL] = "CPUID 0x15's crystal",
    [TSC_RATE_PM_TIMER] = "the PM timer",
    [TSC_RATE_BASE_CLOCK] = "CPUID 0x16's base clock, nominal",
};

// The rate and where it came from; CPUID 0x16's base clock too when it is more than 1% off, as a check.
static void logRate(struct TscRate rate, const struct TscCpuid *cpuid) {
    logInfo("Detected %llu.%03llu MHz TSC, from %s", (unsigned long long)(rate.hz / 1'000'000),
            (unsigned long long)(rate.hz / 1000 % 1000), RATE_SOURCES[rate.source]);
    if (rate.source == TSC_RATE_PM_TIMER) {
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
    struct TscCpuid cpuid = readCpuid();
    if (!cpuid.invariant && tscChoice != TSC_RELIABLE) {
        panic("the TSC is not invariant, so it cannot be the clock (tsc=reliable trusts it)");
    }
    checkAmd(cpuid.invariant);
    struct TscRate rate = findRate(startup, &cpuid);
    clockSetRate(&kernelClock, bootCycles, rate.hz);
    kernelLog.clock_ns = clockNow;
    if (!cpuid.invariant) {
        logWarning("not invariant; trusted, as tsc=reliable says");
    }
    logRate(rate, &cpuid);
}
