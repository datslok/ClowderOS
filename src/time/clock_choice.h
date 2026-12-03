// Which counter is the clock (docs/research/HPET.md): the TSC when it can be trusted, else the HPET, else the ACPI PM
// timer, as Linux's ratings rank them (tsc 300, hpet 250, acpi_pm 200); Linux's clocksource= names one. Chosen once at
// boot: an invariant TSC is required and a core whose TSC warps is parked, so the TSC never fails later and nothing
// switches. Pure.
#pragma once

enum ClockSource : unsigned char {
    CLOCK_NONE,
    CLOCK_TSC,
    CLOCK_HPET,
    CLOCK_PM_TIMER,
};

struct ClockChoiceFacts {
    // Invariant (or tsc=reliable) and not tsc=unstable.
    bool tscTrusted;
    bool hpet;
    bool pmTimer;
    // clocksource=, CLOCK_NONE without it.
    enum ClockSource asked;
};

struct ClockChoice {
    enum ClockSource source;
    // clocksource= named a counter that cannot be the clock: the best one instead, warned of.
    bool askedRefused;
};

struct ClockChoice clockChoose(const struct ClockChoiceFacts *facts);
