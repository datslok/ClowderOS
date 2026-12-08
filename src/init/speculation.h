// The speculation defences at boot (docs/architecture/speculation.md): this CPU read, each defence chosen.
#pragma once

#include "arch/cpu_flaws.h"
#include "arch/retpoline.h"
#include "arch/returns.h"

#include <stdint.h>

// The boot core's, its features corrected. Once the exception table is set, as it tries an MSR the CPU may lack.
struct CpuIdentity speculationReadCpu(void);

// Chosen once page-table isolation is decided, before any thread's vector registers have an area; what is not patched
// in is turned on, on this core. testIbrs: on a hypervisor's CPU without IBRS at entry, it is patched in all the same,
// on TSC_AUX: QEMU stores it, and a program reads it by RDTSCP. As with the real one, no retpolines then.
void speculationDecide(const struct CpuIdentity *cpu, bool isolated, bool testIbrs);

// Each other core as it starts: the switches of the branches' defences and of those microcode makes itself.
void speculationStartCore(void);

// The instructions the defences want patched in, a bit for each PATCH_* (arch/patch.h).
uint32_t speculationPatches(void);

// What the kernel's calls and jumps by pointer become.
enum IndirectForm speculationIndirectForm(void);

// Whether calls by pointer and returns are kept out of cache lines' first halves (ITS).
bool speculationAvoidsFirstHalf(void);

// What the kernel's returns become.
enum ReturnForm speculationReturnForm(void);

// Whether this core's IBRS register holds the kernel's value; true where IBRS is not set at entry. Preemption or
// interrupts off.
bool speculationIbrsHeld(void);

// What RDTSCP must give a program in ECX under testIbrs, 0 without its stand-in.
uint32_t speculationIbrsTestUserValue(void);

// Linux's line for each flaw of this CPU. Apart from the choice: the screen tests need the early lines to fit.
void speculationReport(void);
