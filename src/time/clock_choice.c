#include "time/clock_choice.h"

static bool usable(const struct ClockChoiceFacts *facts, enum ClockSource source) {
    switch (source) {
    case CLOCK_TSC:
        return facts->tscTrusted;
    case CLOCK_HPET:
        return facts->hpet;
    case CLOCK_PM_TIMER:
        return facts->pmTimer;
    case CLOCK_NONE:
        return false;
    }
    return false;
}

// Linux's clocksource_select: the one asked for when it can be used, else the best rated.
struct ClockChoice clockChoose(const struct ClockChoiceFacts *facts) {
    if (facts->asked != CLOCK_NONE && usable(facts, facts->asked)) {
        return (struct ClockChoice){.source = facts->asked};
    }
    struct ClockChoice choice = {.askedRefused = facts->asked != CLOCK_NONE};
    const enum ClockSource ranked[] = {CLOCK_TSC, CLOCK_HPET, CLOCK_PM_TIMER};
    for (unsigned i = 0; i < sizeof(ranked) / sizeof(ranked[0]); i++) {
        if (usable(facts, ranked[i])) {
            choice.source = ranked[i];
            break;
        }
    }
    return choice;
}
