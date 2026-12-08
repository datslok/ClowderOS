// The kernel's clock: the invariant TSC, its rate found once at boot (time/tsc.h), read as nanoseconds since the
// kernel started (time/clock.h); else the HPET or the PM timer (time/clock_choice.h). The kernel reads time only here
// (CLAUDE.md rule 8). Reading it on the TSC costs lfence, rdtsc, a multiply and a few loads, on the HPET about a
// microsecond; nothing runs while no one reads it, so idle costs nothing, but for a narrow counter's read each half
// wrap (time/counter.h).
#pragma once

#include "arch/cpu.h"
#include "settings/settings.h"

#include <stdint.h>

// Linux's tsc=reliable (trust a TSC whose CPU does not say it is invariant: QEMU's software CPU never does) and
// tsc=unstable (never the clock); Linux's clocksource=tsc, hpet or acpi_pm.
extern const struct SettingsTable clockSettings;

// The TSC at the kernel's entry, which the clock's time counts from; the boot core's TSC_ADJUST forced to 0 first,
// as Linux's, logged by clockStart.
void clockMarkBoot(void);

// tsc=reliable: the TSC trusted across cores too, so no core runs Linux's warp test (smp/tsc_sync.h); true too when
// the TSC is not the clock, as the test then protects nothing.
bool clockTscReliable(void);

// The TSC is the clock's counter.
bool clockOnTsc(void);

// The clock's counter for our own lines: "the TSC", "the HPET", "the PM timer".
const char *clockTitle(void);

// The yardsticks when CPUID gives no exact rate, as Linux's order: the HPET (time/kernel_hpet.h), nullptr without
// one; else the ACPI PM timer, its I/O port (0 for none) and whether it counts 32 bits rather than 24 (the FADT's
// TMR_VAL_EXT).
struct ClockCounter;
struct ClockStartup {
    const struct ClockCounter *hpet;
    uint32_t pmTimerPort;
    bool pmTimer32;
};

// Checks the PM timer (time/pm_timer.h), chooses the clock's counter (time/clock_choice.h), starts the clock and gives
// it to the log, logging Linux's "clocksource: Switched to clocksource %s"; on the TSC, its rate and where it came
// from. Panics with no counter to use, or no way to know the TSC's rate. Interrupts off: a window is ~10 ms on
// hardware.
void clockStart(const struct ClockStartup *startup);

// Nanoseconds since clockMarkBoot on the TSC, since clockStart on another counter; 0 before clockStart.
uint64_t clockNow(void);

// The clock's counter now: the TSC, or another stretched to 64 bits.
uint64_t clockCyclesNow(void);

// The TSC, whichever counter the clock is on, for a stretch that begins and ends on one core where clockNow costs too
// much: every way into the kernel and out (sched/cpu_time.h). Not ordered with the instructions around it.
static inline uint64_t clockTsc(void) {
    return cpuCycleCounter();
}

// How long cycles of the TSC lasted, in nanoseconds; on another counter by the TSC's average rate since clockStart.
uint64_t clockTscSpan(uint64_t cycles);

// The first count of the clock's counter at which clockNow reads ns: a timer's deadline in the hardware's terms.
uint64_t clockCyclesAt(uint64_t ns);

// The clock's counter's rate, Hz, as the clock counts it now.
uint64_t clockHz(void);

// What CPUID said of the TSC at clockStart, for the APIC timer's exact rate.
struct TscCpuid;
const struct TscCpuid *clockCpuid(void);

// Once the timers run. On a TSC whose rate was measured against the HPET or the PM timer: Linux's refinement, the rate
// measured again against it over a second from the timer's interrupt, taken when within 1% of the boot's (time/tsc.h).
// On a counter narrower than 64 bits: a read each half wrap, so the stretch never loses a wrap while idle.
void clockStartTimers(void);
