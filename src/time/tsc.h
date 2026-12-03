// The TSC's rate, from the most exact source a machine has (docs/research/TIME.md): a hypervisor's leaf 0x40000010,
// then CPUID 0x15 when it names the crystal; else measured by Linux's rules (arch/x86/kernel/tsc.c) against a reference
// counter, the HPET, else the ACPI PM timer (time/counter.h); CPUID 0x16's base clock only as a last resort. Pure:
// CPUID's values and the counters come from the caller, so tests give a simulated machine.
#pragma once

#include "time/counter.h"

#include <stdint.h>

// The PM timer's rate (ACPI 6.5, 4.8.3.3) and its width without the FADT's 32-bit flag.
static constexpr uint32_t PM_TIMER_HZ = 3'579'545;
static constexpr uint32_t PM_TIMER_MASK_24 = 0xffffff;

// What CPUID says of the TSC, 0 for a leaf the CPU lacks.
struct TscCpuid {
    // 0x80000007 EDX bit 8: one rate whatever the core's speed or sleep state.
    bool invariant;
    // 0x40000010 EAX, the TSC's kHz by VMware's convention, which QEMU and KVM follow; EBX the APIC timer's.
    uint32_t hypervisorKhz;
    uint32_t hypervisorApicKhz;
    // 0x15: the TSC is the crystal (ECX, Hz) times EBX over EAX; Skylake and Kaby Lake leave the crystal 0.
    uint32_t ratioDenominator;
    uint32_t ratioNumerator;
    uint32_t crystalHz;
    // 0x16 EAX: the nominal base clock, MHz.
    uint32_t baseMhz;
};

enum TscRateSource : uint8_t {
    TSC_RATE_NONE,
    TSC_RATE_HYPERVISOR,
    TSC_RATE_CRYSTAL,
    TSC_RATE_HPET,
    TSC_RATE_PM_TIMER,
    TSC_RATE_BASE_CLOCK,
};

struct TscRate {
    uint64_t hz;
    enum TscRateSource source;
};

// The hypervisor's rate, else the crystal's; TSC_RATE_NONE when neither is given.
struct TscRate tscExactRate(const struct TscCpuid *cpuid);

// CPUID 0x16's base clock, nominal (Linux's estimate on Skylake is 3600 ppm off): only when nothing can measure it.
struct TscRate tscBaseClockRate(const struct TscCpuid *cpuid);

// Linux's tsc_read_refs: a reference read is kept only when the two TSC reads around the reference's are closer than
// tscReferenceMostCycles, in at most MAX_RETRIES' 5 tries, so an SMI or an emulation stall is thrown away.
static constexpr unsigned TSC_REFERENCE_TRIES = 5;
// Linux's TSC_DEFAULT_THRESHOLD, the limit before the TSC's rate is known.
static constexpr uint64_t TSC_REFERENCE_UNKNOWN_RATE_CYCLES = 0x20000;

// Linux's limit, tsc_khz >> 5: a 32nd of a millisecond of the TSC at tscHz (31 µs), or the unknown rate's when 0.
// QEMU's software CPU takes some 11 µs for a read of the APIC timer's count, so a fixed 50,000 cycles (Linux's older
// SMI_TRESHOLD) failed it under a busy host.
uint64_t tscReferenceMostCycles(uint64_t tscHz);

// Above any TSC made: a window whose reference has not moved by the time 10 GHz would have counted it gives up.
static constexpr uint64_t TSC_MAX_HZ = 10'000'000'000;

struct TscCalibration {
    uint64_t (*readTsc)(void *context);
    void *context;
    // The HPET or the PM timer, its own context in it.
    const struct ClockCounter *reference;
    // A window, in the reference's ticks.
    uint64_t windowTicks;
    unsigned windows;
    // The TSC's rate once known (for the refinement), else 0: the limit on a reference's read (tscReferenceMostCycles).
    uint64_t tscHz;
};

// The TSC's rate over each window of the reference's ticks, the lowest kept, as Linux's pit_hpet_ptimer_calibrate_cpu
// keeps its tsc_ref_min; 0 when no window could be measured.
uint64_t tscCalibrate(const struct TscCalibration *calibration);

// The reference's count with the TSC just after it.
struct TscReference {
    uint64_t ticks;
    uint64_t tsc;
};

// One reference read as Linux's tsc_read_refs: false when every try was stalled.
bool tscReadReference(const struct TscCalibration *calibration, struct TscReference *reference);

// The TSC's rate between two references of counter; 0 when it did not move (Linux's "hpet or pmtimer available ?").
uint64_t tscRateBetween(const struct TscReference *start, const struct TscReference *end,
                        const struct ClockCounter *counter);

// Linux's tsc_refine_calibration_work, ~1 s after the boot's measure: the new rate is taken only within 1 part in 100
// of the old, as a bigger change means the measure went wrong, not the boot's.
static constexpr uint64_t TSC_REFINE_TOLERANCE = 100;
bool tscRefinementAccepted(uint64_t oldHz, uint64_t newHz);
