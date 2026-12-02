// Which hardware wakes a core, and the APIC timer's arithmetic (docs/research/TIME.md): the TSC deadline when the CPU
// has it and its microcode passes Linux's errata list, else the APIC timer one-shot, whose rate is kept as counts per
// TSC cycle so a refined TSC rate carries over to it. Pure: CPUID's values and the counters come from the caller.
#pragma once

#include "time/tsc.h"

#include <stdint.h>

// What decides the timer, read from the CPU.
struct TimerFacts {
    // CPUID 1 ECX bit 24.
    bool tscDeadline;
    bool hypervisor;
    bool intel;
    unsigned family;
    unsigned model;
    unsigned stepping;
    uint32_t microcode;
};

struct TimerChoice {
    bool tscDeadline;
    // Not 0: the TSC deadline was refused for an erratum fixed by this microcode revision, Linux's "TSC_DEADLINE
    // disabled due to Errata; please update microcode to version: 0x%x (or later)".
    uint32_t microcodeNeeded;
};

// Linux's apic_validate_deadline_timer: the CPU's bit; under a hypervisor trusted; on the Intel models of its
// deadline_match table only from the microcode revision it names.
struct TimerChoice timerChoose(const struct TimerFacts *facts);

// The APIC timer's rate as counts per TSC cycle, shifted left 32: a wait in cycles times it, shifted back, is its
// count.
static constexpr unsigned APIC_TIMER_SHIFT = 32;

enum ApicTimerSource : uint8_t {
    APIC_TIMER_NONE,
    // CPUID 0x40000010 EBX, the APIC timer's kHz by VMware's convention.
    APIC_TIMER_HYPERVISOR,
    // CPUID 0x15 ECX: on Intel the core crystal drives the APIC timer, so Linux sets lapic_timer_period from it.
    APIC_TIMER_CRYSTAL,
    APIC_TIMER_MEASURED,
};

struct ApicTimerRate {
    uint64_t countsPerCycle;
    enum ApicTimerSource source;
};

// The rate CPUID gives exactly, for a TSC at tscHz; APIC_TIMER_NONE when it gives none.
struct ApicTimerRate apicTimerExactRate(const struct TscCpuid *cpuid, uint64_t tscHz);

// Linux's limits for the APIC timer's count (lapic_init_clockevent): at least 0xf, so the interrupt cannot come before
// the write that armed it has finished; at most 0x7fffffff. A longer wait fires early and is set again.
static constexpr uint32_t APIC_TIMER_MIN_COUNT = 0xf;
static constexpr uint32_t APIC_TIMER_MAX_COUNT = 0x7fffffff;

// The initial count for a wait of cycles, rounded up and clamped to Linux's limits.
uint32_t apicTimerCount(uint64_t cycles, uint64_t countsPerCycle);

// Measuring the APIC timer against the TSC: the timer counting down from its largest count, masked.
struct ApicTimerCalibration {
    uint64_t (*readTsc)(void *context);
    uint32_t (*readCount)(void *context);
    void *context;
    uint64_t windowCycles;
};

// The counts over a window of windowCycles, each end a count between two TSC reads kept only when they are closer
// than TSC_REFERENCE_MAX_CYCLES (Linux's tsc_read_refs) and placed at their middle; 0 when every try stalled, or the
// timer stopped or never moved.
uint64_t apicTimerMeasure(const struct ApicTimerCalibration *calibration);
