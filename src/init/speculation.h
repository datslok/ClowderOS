// The speculation defences at boot (docs/architecture/speculation.md): this CPU read, each defence chosen.
#pragma once

#include "arch/cpu_flaws.h"
#include "arch/retpoline.h"
#include "arch/returns.h"

#include <stdint.h>

// The boot core's, its features corrected. Once the exception table is set, as it tries an MSR the CPU may lack.
struct CpuIdentity speculationReadCpu(void);

// Chosen once page-table isolation is decided, before any thread's vector registers have an area; what is not patched
// in is turned on, on this core. The tests (test-ibrs, test-wishes), on a hypervisor's CPU without IBRS at entry, use
// TSC_AUX for IA32_SPEC_CTRL: QEMU stores it, and a program reads it by RDTSCP. ibrs: IBRS at entry patched in all the
// same; as with the real one, no retpolines then. wishes: the defences between programs by prctl.
struct SpeculationTests {
    bool ibrs;
    bool wishes;
};
void speculationDecide(const struct CpuIdentity *cpu, bool isolated, struct SpeculationTests tests);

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

// What RDTSCP must give a program that wishes nothing in ECX, 0 without the stand-in; the second, 0 without test-ibrs
// too.
uint32_t speculationStandInValue(void);
uint32_t speculationIbrsTestUserValue(void);

// Linux's line for each flaw of this CPU. Apart from the choice: the screen tests need the early lines to fit.
void speculationReport(void);
