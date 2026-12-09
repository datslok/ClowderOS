// The kernel's function calls on other cores (smp/call.h): the requests, the call-function vector's handler, and
// Linux's smp_call_function. Kernel glue, not built into the Windows tests.
#pragma once

#include <stdint.h>

// Right after smpStopStart, before any other core is let go: room for the requests and inboxes, the handler in place.
// Without room, nothing: smpCallOthers then fails once other cores are online.
void smpCallStart(void);

// run(argument) on every other online core, waited for, as Linux's smp_call_function(wait): true once each has run it
// or gone offline. False, and run nowhere, with interrupts off (in an interrupt handler too), where two cores calling
// each other would each wait for ever, or without smpCallStart's room once other cores are online.
bool smpCallOthers(void (*run)(void *argument), void *argument);

// The same on each online core in cores (a bit a possible core) but this one, Linux's on_each_cpu_mask without this
// core's run.
bool smpCallCores(const uint64_t *cores, void (*run)(void *argument), void *argument);
