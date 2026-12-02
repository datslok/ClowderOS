// The kernel's timers: one queue of events a core (time/timer.h) on the hardware chosen at boot (time/timer_device.h),
// the TSC deadline or the APIC timer one-shot, on VECTOR_LOCAL_TIMER. Nothing queued, nothing armed: an idle core
// takes no timer interrupt at all. Cost: an interrupt only when an event is due; a write to the hardware only when the
// earliest deadline changes.
#pragma once

#include "time/timer.h"

#include <stdint.h>

// Once the clock and the boot core's APIC run: the hardware chosen and logged, its interrupt handled, then an event a
// millisecond ahead waited for with interrupts on, so the timer is proven. Panics when it never fires: nothing could
// wake an idle core.
void timerStart(void);

// Another core's, once its APIC runs: the boot core's choice and the APIC timer's rate it found, as Linux's other
// cores reuse the boot CPU's lapic_timer_period; nothing armed, nothing logged.
void timerStartCore(void);

// event (its expire filled) runs from the timer's interrupt once the clock reaches deadlineNs; an event already armed
// moves. From any context.
void timerArm(struct TimerEvent *event, uint64_t deadlineNs);

// event will not run; nothing when it is not armed.
void timerDisarm(struct TimerEvent *event);
