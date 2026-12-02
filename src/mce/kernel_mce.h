// The kernel's machine-check banks: the boot core's set up on the real MSRs and CR4, then polled on its timer
// (mce/mce.h). One core until the SMP step starts the others, each then running both on itself.
#pragma once

#include <stdint.h>

// Once the #MC's IST stack is in place: the #MC's handler set, the banks set up, the leftovers logged, CR4.MCE set.
// Nothing with mce=off or on a CPU without MCE and MCA.
void mceStart(void);

// Once the kernel's timer runs: the first poll a check interval on; none with mce=ignore_ce or mce.check_interval=0.
void mceStartPolling(void);

// Errors the boot core has logged so far.
uint64_t mceLogged(void);

// Machine-check exceptions the boot core has taken so far.
uint64_t mceExceptions(void);
