// A counter that tells time: the TSC, the HPET or the ACPI PM timer, as Linux's clocksource holds it (a name, a read,
// a mask, a rate; docs/research/HPET.md). The clock counts one, the TSC's calibration measures against another. A
// counter narrower than 64 bits is stretched to 64 from the last value seen, so the clock never sees it wrap.
#pragma once

#include <stdint.h>

struct ClockCounter {
    // Linux's clocksource name: "tsc", "hpet", "acpi_pm".
    const char *name;
    // For our own lines: "the TSC", "the HPET", "the PM timer".
    const char *title;
    uint64_t (*read)(void *context);
    void *context;
    // Its bits: a 24-bit counter's 0xffffff, a 64-bit one's all ones. Differences are taken under it, so a wrap counts.
    uint64_t mask;
    uint64_t hz;
};

// The stretch's last value. Any reader moves it forward once it is a quarter of a wrap behind, so readers write it
// rarely; something must read at least once a wrap (the clock's timer, each half wrap), or a wrap is lost. Lock-free:
// one compare-exchange, which a reader losing to another simply skips; an NMI may read in the middle of anything.
struct CounterStretch {
    uint64_t last;
};

// The counter read and stretched to 64 bits: last plus how far it moved since, right while less than one wrap has
// passed since last. A 64-bit counter's value comes back as it is.
uint64_t counterRead(struct CounterStretch *stretch, const struct ClockCounter *counter);

// Nanoseconds in half a wrap, how often the clock's timer must read a narrow counter; 0 for one of 64 bits, which
// never needs it (5,800 years at 100 MHz).
uint64_t counterHalfWrap_ns(const struct ClockCounter *counter);
