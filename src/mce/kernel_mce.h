// The kernel's machine-check banks: a core's set up on the real MSRs and CR4, then polled on its timer (mce/mce.h),
// each core's state its own (arch/per_core.h); the boot core's alone until the other cores start.
#pragma once

#include <stdint.h>

// Once the #MC's IST stack is in place and the cores are counted: the #MC's handler set, room for the broadcast's
// rendezvous (every possible core's banks and bit), then the boot core's banks (mceStartThisCore).
void mceStart(void);

// Another core's, the handler already set (sealed read-only after init): its banks set up, the leftovers logged,
// CR4.MCE set. Nothing with mce=off or on a CPU without MCE and MCA.
void mceStartThisCore(void);

// Once the kernel's timer runs: the first poll a check interval on; none with mce=ignore_ce or mce.check_interval=0.
void mceStartPolling(void);

// Errors this core has logged so far.
uint64_t mceLogged(void);

// Machine-check exceptions this core has taken so far.
uint64_t mceExceptions(void);
