// The ACPI PM timer's check before it is trusted, as Linux's init_acpi_pm_clocksource (drivers/clocksource/acpi_pm.c;
// docs/research/HPET.md): some chipsets' timer reads went backwards. Pure: the counter is the caller's.
#pragma once

#include "time/counter.h"

// Linux's ACPI_PM_MONOTONICITY_CHECKS rounds, each of at most ACPI_PM_READ_CHECKS reads for one that differs.
static constexpr unsigned PM_TIMER_ROUNDS = 10;
static constexpr unsigned PM_TIMER_READS = 10'000;
// Below this, a smaller value is the timer's wrap, not a step back.
static constexpr uint64_t PM_TIMER_WRAP_SLACK = 0xfff;

// Each round reads a value, then reads until one differs: larger passes, smaller passes only below the slack (a
// wrap). 0; -EINVAL for a step back ("PM-Timer had inconsistent results: %#llx, %#llx - aborting."), -ENODEV for a
// timer that never moved ("PM-Timer failed consistency check  (%#llx) - aborting.", Linux's two spaces). Linux waits
// 100 µs times the round before each; here the rounds follow each other, as no delay can be timed before the clock.
int pmTimerCheck(const struct ClockCounter *pmTimer);
