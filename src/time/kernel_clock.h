// The kernel's clock: the invariant TSC, its rate found once at boot (time/tsc.h), read as nanoseconds since the
// kernel started (time/clock.h). The kernel reads time only here (CLAUDE.md rule 8). Reading it costs lfence, rdtsc,
// a multiply and a few loads; nothing runs while no one reads it, so idle costs nothing.
#pragma once

#include <stdint.h>

#include "settings/settings.h"

// Linux's tsc=reliable: trust a TSC whose CPU does not say it is invariant (QEMU's software CPU never does).
extern const struct SettingsTable clockSettings;

// The TSC at the kernel's entry, which the clock's time counts from.
void clockMarkBoot(void);

// The ACPI PM timer, the boot's yardstick when CPUID gives no exact rate: its I/O port (0 for none) and whether it
// counts 32 bits rather than 24 (the FADT's TMR_VAL_EXT).
struct ClockStartup {
    uint32_t pmTimerPort;
    bool pmTimer32;
};

// Finds the TSC's rate, starts the clock and gives it to the log, logging where the rate came from. Panics without an
// invariant TSC (unless tsc=reliable) or any way to know its rate. Interrupts off: a window is ~10 ms on hardware.
void clockStart(const struct ClockStartup *startup);

// Nanoseconds since clockMarkBoot; 0 before clockStart.
uint64_t clockNow(void);
