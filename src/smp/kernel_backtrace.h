// The kernel's NMI backtraces of every core (smp/backtrace.h): the masks, the NMI's handler, a request from the
// command line's tests and the panic's hooks. Kernel glue, not built into the Windows tests.
#pragma once

#include <stdint.h>

#include "log/log.h"
#include "settings/settings.h"

// Right after smpStopStart, before any other core is let go: room for the masks, the handler in place; now is the
// kernel's clock, for the wait. Without room, nothing: no backtrace is then taken.
void smpBacktraceStart(uint64_t (*now)(void));

// Linux's trigger_all_cpu_backtrace from this core, onto the kernel's log (sysrq 'l' once there is a keyboard);
// false when another runs, or before smpBacktraceStart.
bool smpBacktraceAll(void);

// The panic's hooks (log/panic.h): every other core's backtrace into its deferred log, before the stop; the lines
// around them and the copies, after the call trace.
void smpBacktraceOthersForPanic(void);
void smpBacktraceReportForPanic(struct Log *log);

// Linux's nmi_backtrace.backtrace_idle.
extern const struct SettingsTable smpBacktraceSettings;
