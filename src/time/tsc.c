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

uint64_t tscReferenceMostCycles(uint64_t tscHz) {
    return tscHz != 0 ? tscHz / HZ_PER_KHZ >> 5 : TSC_REFERENCE_UNKNOWN_RATE_CYCLES;
}

bool tscReadReference(const struct TscCalibration *calibration, struct TscReference *reference) {
    uint64_t most = tscReferenceMostCycles(calibration->tscHz);
    for (unsigned attempt = 0; attempt < TSC_REFERENCE_TRIES; attempt++) {
        uint64_t before = calibration->readTsc(calibration->context);
        reference->ticks = calibration->reference->read(calibration->reference->context);
        reference->tsc = calibration->readTsc(calibration->context);
        if (reference->tsc - before < most) {
            return true;
        }
    }
    return false;
}

uint64_t tscRateBetween(const struct TscReference *start, const struct TscReference *end,
                        const struct ClockCounter *counter) {
    uint64_t ticks = (end->ticks - start->ticks) & counter->mask;
    if (ticks == 0) {
        return 0;
    }
    return wideDivide((unsigned __int128)(end->tsc - start->tsc) * counter->hz, ticks);
}

bool tscRefinementAccepted(uint64_t oldHz, uint64_t newHz) {
    uint64_t difference = newHz > oldHz ? newHz - oldHz : oldHz - newHz;
    return newHz != 0 && difference <= oldHz / TSC_REFINE_TOLERANCE;
}

static uint64_t ticksSince(const struct ClockCounter *reference, uint64_t start) {
    return (reference->read(reference->context) - start) & reference->mask;
}

// One window's rate, or 0: the first reference, a spin until the reference has counted the window, the second.
static uint64_t measureWindow(const struct TscCalibration *calibration) {
    struct TscReference start;
    if (!tscReadReference(calibration, &start)) {
        return 0;
    }
    const struct ClockCounter *reference = calibration->reference;
    uint64_t giveUp = wideDivide((unsigned __int128)TSC_MAX_HZ * calibration->windowTicks, reference->hz);
    while (ticksSince(reference, start.ticks) < calibration->windowTicks) {
        if (calibration->readTsc(calibration->context) - start.tsc > giveUp) {
            return 0;
        }
    }
    struct TscReference end;
    if (!tscReadReference(calibration, &end)) {
        return 0;
    }
    return tscRateBetween(&start, &end, reference);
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
