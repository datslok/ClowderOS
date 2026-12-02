#include "time/tsc.h"

#include "lib/wide.h"

static constexpr uint64_t HZ_PER_KHZ = 1000;
static constexpr uint64_t HZ_PER_MHZ = 1'000'000;

struct TscRate tscExactRate(const struct TscCpuid *cpuid) {
    if (cpuid->hypervisorKhz != 0) {
        return (struct TscRate){.hz = cpuid->hypervisorKhz * HZ_PER_KHZ, .source = TSC_RATE_HYPERVISOR};
    }
    if (cpuid->crystalHz != 0 && cpuid->ratioDenominator != 0 && cpuid->ratioNumerator != 0) {
        uint64_t hz = (uint64_t)cpuid->crystalHz * cpuid->ratioNumerator / cpuid->ratioDenominator;
        return (struct TscRate){.hz = hz, .source = TSC_RATE_CRYSTAL};
    }
    return (struct TscRate){.source = TSC_RATE_NONE};
}

struct TscRate tscBaseClockRate(const struct TscCpuid *cpuid) {
    if (cpuid->baseMhz == 0) {
        return (struct TscRate){.source = TSC_RATE_NONE};
    }
    return (struct TscRate){.hz = cpuid->baseMhz * HZ_PER_MHZ, .source = TSC_RATE_BASE_CLOCK};
}

bool tscReadReference(const struct TscCalibration *calibration, struct TscReference *reference) {
    for (unsigned attempt = 0; attempt < TSC_REFERENCE_TRIES; attempt++) {
        uint64_t before = calibration->readTsc(calibration->context);
        reference->ticks = calibration->readPmTimer(calibration->context);
        reference->tsc = calibration->readTsc(calibration->context);
        if (reference->tsc - before < TSC_REFERENCE_MAX_CYCLES) {
            return true;
        }
    }
    return false;
}

uint64_t tscRateBetween(const struct TscReference *start, const struct TscReference *end, uint32_t pmTimerMask) {
    uint32_t ticks = (end->ticks - start->ticks) & pmTimerMask;
    if (ticks == 0) {
        return 0;
    }
    return wideDivide((unsigned __int128)(end->tsc - start->tsc) * PM_TIMER_HZ, ticks);
}

bool tscRefinementAccepted(uint64_t oldHz, uint64_t newHz) {
    uint64_t difference = newHz > oldHz ? newHz - oldHz : oldHz - newHz;
    return newHz != 0 && difference <= oldHz / TSC_REFINE_TOLERANCE;
}

static uint32_t ticksSince(const struct TscCalibration *calibration, uint32_t start) {
    return (calibration->readPmTimer(calibration->context) - start) & calibration->pmTimerMask;
}

// One window's rate, or 0: the first reference, a spin until the PM timer has counted the window, the second.
static uint64_t measureWindow(const struct TscCalibration *calibration) {
    struct TscReference start;
    if (!tscReadReference(calibration, &start)) {
        return 0;
    }
    uint64_t giveUp = wideDivide((unsigned __int128)TSC_MAX_HZ * calibration->windowTicks, PM_TIMER_HZ);
    while (ticksSince(calibration, start.ticks) < calibration->windowTicks) {
        if (calibration->readTsc(calibration->context) - start.tsc > giveUp) {
            return 0;
        }
    }
    struct TscReference end;
    if (!tscReadReference(calibration, &end)) {
        return 0;
    }
    return tscRateBetween(&start, &end, calibration->pmTimerMask);
}

uint64_t tscCalibrate(const struct TscCalibration *calibration) {
    uint64_t lowest = 0;
    for (unsigned window = 0; window < calibration->windows; window++) {
        uint64_t hz = measureWindow(calibration);
        if (hz != 0 && (lowest == 0 || hz < lowest)) {
            lowest = hz;
        }
    }
    return lowest;
}
