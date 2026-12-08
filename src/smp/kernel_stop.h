// The kernel's stop of the other cores (smp/stop.h): the online cores' bitmap, the stop vector's and the NMI's
// handlers, and the panic's hook. Kernel glue, not built into the Windows tests.
#pragma once

#include <stdint.h>

// Before any other core is let go: room for possible cores' bits and APIC IDs, the boot core (number 0, bootApicId)
// online, the handlers in place; now is the kernel's clock, for the waits. Without room, nothing: the panic then stops
// no core.
void smpStopStart(unsigned possible, uint32_t bootApicId, uint64_t (*now)(void));

// By the boot core before it lets core number go.
void smpStopKnowCore(unsigned number, uint32_t apicId);

// By each core as it comes online, as Linux's set_cpu_online in start_secondary.
void smpStopCoreOnline(unsigned number);

// The cores online now, as Linux's num_online_cpus.
unsigned smpOnlineCount(void);

// The online cores' bitmap and each core's APIC ID, possible of each; possible 0 before smpStopStart, or without room.
struct SmpCoresKnown {
    const uint64_t *online;
    const uint32_t *apicIds;
    unsigned possible;
};
struct SmpCoresKnown smpCoresKnown(void);

// A boot test's longer wait for the stop vector (struct SmpStop's testWait_ns), before the stop.
void smpStopTestWait(uint64_t wait_ns);

// The panic's hook (log/panic.h): every other core stopped as Linux's; true when some needed an NMI. Then this core's
// APIC is turned off too, as Linux's native_stop_other_cpus ends.
bool smpStopOtherCores(void);
