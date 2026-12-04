// The kernel's HPET: found from ACPI's table, checked and set counting once at boot (time/hpet.h,
// docs/architecture/time.md), for the clock when the TSC cannot be it and for measuring the TSC. Reading it is one
// uncached load, about a microsecond (docs/research/HPET.md); nothing runs while no one reads it.
#pragma once

#include "settings/settings.h"
#include "time/counter.h"

#include <stdint.h>

// Linux's hpet=disable,force (comma-separated words) and nohpet.
extern const struct SettingsTable hpetSettings;

// How the registers are reached: uncached and writable, as Linux's ioremap (init/memory.h's memoryMapRegisters).
struct HpetMapping {
    int (*map)(uint64_t physical, uint64_t size, void **address);
    void (*unmap)(const void *address);
};

// Once ACPI's tables are read: the table read (hpet=force mends its bogus base), Intel's PC10 checked, the registers
// mapped and started, logging Linux's lines and its "hpet0: 3 comparators, 64-bit 100.000000 MHz counter". The HPET as
// a counter, "hpet", read as 64 bits in one load when it has them, else its 32; nullptr with none, told not to, or
// refused (its registers then unmapped).
const struct ClockCounter *hpetKernelStart(const struct HpetMapping *mapping);

// Channel 0 as every core's timer when the APIC timer cannot be one (time/hpet.h's events, ISA IRQ 0 by the legacy
// route): false without a started HPET or a legacy route. Then armed waitNs ahead, or stopped; with interrupts off,
// as only one core arms it at a time (time/broadcast.h's lock).
bool hpetKernelEventStart(void);
void hpetKernelEventArm(uint64_t waitNs);
void hpetKernelEventStop(void);
