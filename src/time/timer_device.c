#include "time/timer_device.h"

#include "lib/wide.h"

#include <stddef.h>

// Linux's deadline_match (arch/x86/kernel/apic/apic.c), family 6 models by intel-family.h's numbers: the TSC deadline
// is broken on these steppings below the microcode revision named.
struct DeadlineErratum {
    uint8_t model;
    uint8_t firstStepping;
    uint8_t lastStepping;
    uint32_t microcode;
};

static constexpr uint8_t ALL_STEPPINGS = 0xf;

static const struct DeadlineErratum DEADLINE_ERRATA[] = {
    {.model = 0x3f, .firstStepping = 2, .lastStepping = 2, .microcode = 0x3a},       // Haswell-X, EP
    {.model = 0x3f, .firstStepping = 4, .lastStepping = 4, .microcode = 0x0f},       // Haswell-X, EX
    {.model = 0x4f, .lastStepping = ALL_STEPPINGS, .microcode = 0x0b000020},         // Broadwell-X
    {.model = 0x56, .firstStepping = 2, .lastStepping = 2, .microcode = 0x00000011}, // Broadwell-D
    {.model = 0x56, .firstStepping = 3, .lastStepping = 3, .microcode = 0x0700000e},
    {.model = 0x56, .firstStepping = 4, .lastStepping = 4, .microcode = 0x0f00000c},
    {.model = 0x56, .firstStepping = 5, .lastStepping = 5, .microcode = 0x0e000003},
    {.model = 0x55, .firstStepping = 3, .lastStepping = 3, .microcode = 0x01000136}, // Skylake-X
    {.model = 0x55, .firstStepping = 4, .lastStepping = 4, .microcode = 0x02000014},
    {.model = 0x55, .firstStepping = 5, .lastStepping = ALL_STEPPINGS, .microcode = 0},
    {.model = 0x3c, .lastStepping = ALL_STEPPINGS, .microcode = 0x22}, // Haswell
    {.model = 0x45, .lastStepping = ALL_STEPPINGS, .microcode = 0x20}, // Haswell-L
    {.model = 0x46, .lastStepping = ALL_STEPPINGS, .microcode = 0x17}, // Haswell-G
    {.model = 0x3d, .lastStepping = ALL_STEPPINGS, .microcode = 0x25}, // Broadwell
    {.model = 0x47, .lastStepping = ALL_STEPPINGS, .microcode = 0x17}, // Broadwell-G
    {.model = 0x4e, .lastStepping = ALL_STEPPINGS, .microcode = 0xb2}, // Skylake-L
    {.model = 0x5e, .lastStepping = ALL_STEPPINGS, .microcode = 0xb2}, // Skylake
    {.model = 0x8e, .lastStepping = ALL_STEPPINGS, .microcode = 0x52}, // Kaby Lake-L
    {.model = 0x9e, .lastStepping = ALL_STEPPINGS, .microcode = 0x52}, // Kaby Lake
};

// The first entry matching, as x86_match_cpu; nullptr for none.
static const struct DeadlineErratum *findErratum(const struct TimerFacts *facts) {
    if (!facts->intel || facts->family != 6) {
        return nullptr;
    }
    for (size_t i = 0; i < sizeof(DEADLINE_ERRATA) / sizeof(DEADLINE_ERRATA[0]); i++) {
        const struct DeadlineErratum *erratum = &DEADLINE_ERRATA[i];
        if (erratum->model == facts->model && facts->stepping >= erratum->firstStepping &&
            facts->stepping <= erratum->lastStepping) {
            return erratum;
        }
    }
    return nullptr;
}

struct TimerChoice timerChoose(const struct TimerFacts *facts) {
    if (!facts->tscDeadline) {
        return (struct TimerChoice){};
    }
    if (facts->hypervisor) {
        return (struct TimerChoice){.tscDeadline = true};
    }
    const struct DeadlineErratum *erratum = findErratum(facts);
    if (erratum != nullptr && facts->microcode < erratum->microcode) {
        return (struct TimerChoice){.microcodeNeeded = erratum->microcode};
    }
    return (struct TimerChoice){.tscDeadline = true};
}

static uint64_t countsPerCycle(uint64_t apicHz, uint64_t tscHz) {
    return wideDivide((unsigned __int128)apicHz << APIC_TIMER_SHIFT, tscHz);
}

struct ApicTimerRate apicTimerExactRate(const struct TscCpuid *cpuid, uint64_t tscHz) {
    if (tscHz == 0) {
        return (struct ApicTimerRate){};
    }
    if (cpuid->hypervisorApicKhz != 0) {
        return (struct ApicTimerRate){.countsPerCycle = countsPerCycle(cpuid->hypervisorApicKhz * 1000ull, tscHz),
                                      .source = APIC_TIMER_HYPERVISOR};
    }
    if (cpuid->crystalHz != 0) {
        return (struct ApicTimerRate){.countsPerCycle = countsPerCycle(cpuid->crystalHz, tscHz),
                                      .source = APIC_TIMER_CRYSTAL};
    }
    return (struct ApicTimerRate){};
}

uint32_t apicTimerCount(uint64_t cycles, uint64_t countsPerCycle) {
    unsigned __int128 scaled = (unsigned __int128)cycles * countsPerCycle;
    unsigned __int128 counts = (scaled + ((1ull << APIC_TIMER_SHIFT) - 1)) >> APIC_TIMER_SHIFT;
    if (counts < APIC_TIMER_MIN_COUNT) {
        return APIC_TIMER_MIN_COUNT;
    }
    return counts > APIC_TIMER_MAX_COUNT ? APIC_TIMER_MAX_COUNT : (uint32_t)counts;
}

// The count with the clock's cycles at the middle of the two reads around it.
struct CountReference {
    uint32_t count;
    uint64_t tsc;
};

static bool readCountReference(const struct ApicTimerCalibration *calibration, struct CountReference *reference) {
    for (unsigned attempt = 0; attempt < TSC_REFERENCE_TRIES; attempt++) {
        uint64_t before = calibration->readCycles(calibration->context);
        reference->count = calibration->readCount(calibration->context);
        uint64_t after = calibration->readCycles(calibration->context);
        if (after - before < calibration->bracketMost) {
            reference->tsc = before + (after - before) / 2;
            return true;
        }
    }
    return false;
}

static struct ApicTimerMeasurement measureOnce(const struct ApicTimerCalibration *calibration) {
    struct CountReference start;
    if (!readCountReference(calibration, &start)) {
        return (struct ApicTimerMeasurement){.failure = APIC_MEASURE_START_STALLED};
    }
    while (calibration->readCycles(calibration->context) - start.tsc < calibration->windowCycles) {
    }
    struct CountReference end;
    if (!readCountReference(calibration, &end)) {
        return (struct ApicTimerMeasurement){.failure = APIC_MEASURE_END_STALLED};
    }
    if (end.count == 0 || end.count >= start.count || end.tsc <= start.tsc) {
        return (struct ApicTimerMeasurement){.failure = APIC_MEASURE_NO_COUNT};
    }
    uint64_t rate = wideDivide((unsigned __int128)(start.count - end.count) << APIC_TIMER_SHIFT, end.tsc - start.tsc);
    return (struct ApicTimerMeasurement){.countsPerCycle = rate, .failure = APIC_MEASURE_DONE};
}

// The timer keeps counting down from where the last try left it: 3 windows of 30 ms are 90 million counts at 1 GHz,
// far from its 2^32.
struct ApicTimerMeasurement apicTimerMeasure(const struct ApicTimerCalibration *calibration) {
    struct ApicTimerMeasurement measured = {};
    for (unsigned attempt = 0; attempt < APIC_MEASURE_TRIES; attempt++) {
        measured = measureOnce(calibration);
        if (measured.failure == APIC_MEASURE_DONE) {
            break;
        }
    }
    return measured;
}
