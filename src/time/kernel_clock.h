// The kernel's clock: the invariant TSC, its rate found once at boot (time/tsc.h), read as nanoseconds since the
// kernel started (time/clock.h). The kernel reads time only here (CLAUDE.md rule 8). Reading it costs lfence, rdtsc,
// a multiply and a few loads; nothing runs while no one reads it, so idle costs nothing.
#pragma once

#include <stdint.h>

#include "settings/settings.h"

// Linux's tsc=reliable: trust a TSC whose CPU does not say it is invariant (QEMU's software CPU never does).
extern const struct SettingsTable clockSettings;

// The TSC at the kernel's entry, which the clock's time counts from; the boot core's TSC_ADJUST forced to 0 first,
// as Linux's, logged by clockStart.
void clockMarkBoot(void);

// tsc=reliable: the TSC trusted across cores too, so no core runs Linux's warp test (smp/tsc_sync.h).
bool clockTscReliable(void);

// The yardsticks when CPUID gives no exact rate, as Linux's order: the HPET (time/kernel_hpet.h), nullptr without
// one; else the ACPI PM timer, its I/O port (0 for none) and whether it counts 32 bits rather than 24 (the FADT's
// TMR_VAL_EXT).
struct ClockCounter;
struct ClockStartup {
    const struct ClockCounter *hpet;
    uint32_t pmTimerPort;
    bool pmTimer32;
};

// Finds the TSC's rate, starts the clock and gives it to the log, logging where the rate came from. Panics without an
// invariant TSC (unless tsc=reliable) or any way to know its rate. Interrupts off: a window is ~10 ms on hardware.
void clockStart(const struct ClockStartup *startup);

// Nanoseconds since clockMarkBoot; 0 before clockStart.
uint64_t clockNow(void);

// The first TSC count at which clockNow reads ns: a timer's deadline in the hardware's terms.
uint64_t clockTscAt(uint64_t ns);

// The TSC's rate, Hz, as the clock counts it now.
uint64_t clockHz(void);

// What CPUID said of the TSC at clockStart, for the APIC timer's exact rate.
struct TscCpuid;
const struct TscCpuid *clockCpuid(void);

// Once the timers run, when the rate was measured against the HPET or the PM timer: Linux's refinement, the rate
// measured again against it over a second from the timer's interrupt, taken when within 1% of the boot's (time/tsc.h).
void clockStartRefinement(void);
