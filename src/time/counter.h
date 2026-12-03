// A counter that tells time: the TSC, the HPET or the ACPI PM timer, as Linux's clocksource holds it (a name, a read,
// a mask, a rate; docs/research/HPET.md). The clock counts one, the TSC's calibration measures against another.
#pragma once

#include <stdint.h>

struct ClockCounter {
    // Linux's clocksource name: "tsc", "hpet", "acpi_pm".
    const char *name;
    uint64_t (*read)(void *context);
    void *context;
    // Its bits: a 24-bit counter's 0xffffff, a 64-bit one's all ones. Differences are taken under it, so a wrap counts.
    uint64_t mask;
    uint64_t hz;
};
