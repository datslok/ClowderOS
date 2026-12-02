// The TSC's rate, from the most exact source a machine has (docs/research/TIME.md): a hypervisor's leaf 0x40000010,
// then CPUID 0x15 when it names the crystal; else measured against the ACPI PM timer by Linux's rules
// (arch/x86/kernel/tsc.c); CPUID 0x16's base clock only as a last resort. Pure: CPUID's values and the two counters
// come from the caller, so tests give a simulated machine.
#pragma once

#include <stdint.h>

// The PM timer's rate (ACPI 6.5, 4.8.3.3) and its width without the FADT's 32-bit flag.
static constexpr uint32_t PM_TIMER_HZ = 3'579'545;
static constexpr uint32_t PM_TIMER_MASK_24 = 0xffffff;

// What CPUID says of the TSC, 0 for a leaf the CPU lacks.
struct TscCpuid {
    // 0x80000007 EDX bit 8: one rate whatever the core's speed or sleep state.
    bool invariant;
    // 0x40000010 EAX, the TSC's kHz by VMware's convention, which QEMU and KVM follow.
    uint32_t hypervisorKhz;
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

// Linux's tsc_read_refs: a reference read is kept only when the two TSC reads around the PM timer's are closer than
// SMI_TRESHOLD's 50,000 cycles, in at most MAX_RETRIES' 5 tries, so an SMI or an emulation stall is thrown away.
static constexpr uint64_t TSC_REFERENCE_MAX_CYCLES = 50'000;
static constexpr unsigned TSC_REFERENCE_TRIES = 5;
// Above any TSC made: a window whose PM timer has not moved by the time 10 GHz would have counted it gives up.
static constexpr uint64_t TSC_MAX_HZ = 10'000'000'000;

struct TscCalibration {
    uint64_t (*readTsc)(void *context);
    uint32_t (*readPmTimer)(void *context);
    void *context;
    // PM_TIMER_MASK_24, or all 32 bits with the FADT's flag.
    uint32_t pmTimerMask;
    uint32_t windowTicks;
    unsigned windows;
};

// The TSC's rate over each window of the PM timer's ticks, the lowest kept, as Linux's pit_hpet_ptimer_calibrate_cpu
// keeps its tsc_ref_min; 0 when no window could be measured.
uint64_t tscCalibrate(const struct TscCalibration *calibration);
