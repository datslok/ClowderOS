// The other cores moved off the loader's memory onto the kernel's, before that memory is reclaimed
// (docs/architecture/smp.md). Each core to start gets its per-core copy, its GDT and TSS there, its IST stacks and
// a kernel stack, then waits for go; the others are parked on the kernel's tables on no stack.
#pragma once

#include "acpi/madt.h"
#include "boot/boot.h"

#include <stddef.h>
#include <stdint.h>

struct SmpReleaseSetup {
    // The kernel's top page table, physical, and the CR4 protections the boot core turned on beside the loader's.
    uint64_t pageTable;
    uint64_t cr4;
    // The clock, in ns, for the wait's timeout: Linux's 10 s.
    uint64_t (*now)(void);
    // The MADT, whose enabled cores are checked against those the loader started; nullptr without one.
    const struct Madt *madt;
};

// Releases every core the loader started but the boot core and waits for each to arrive on the kernel's memory,
// logging the count; a core that reached another's per-core copy panics. Then logs each core the MADT and the loader
// disagree on. Returns how many never arrived: then the loader's memory, which they still run in, must be kept.
size_t smpReleaseCores(const struct BootInfo *info, const struct SmpReleaseSetup *setup);

struct SmpStartSetup {
    // Each core's systems (its own NMI state, generator, banks, APIC, timer), run on go.
    void (*systems)(void);
    // The clock, in ns, and the TSC's rate, for the waits and the warp test's length.
    uint64_t (*now)(void);
    uint64_t tscHz;
    // tsc=reliable: no warp test (smp/tsc_sync.h); test-tsc-sync runs it anyway, for QEMU, whose CPU is never
    // invariant and so always runs reliable.
    bool tscReliable;
    bool tscTest;
};

// Once the boot core's APIC and timers run: logs Linux's "Bringing up secondary CPUs ...", checks each core's TSC
// against its own as Linux's (smp/tsc_sync.h), sends each parked core and any whose TSC failed INIT (Linux's
// send_init_sequence: it then waits for a STARTUP IPI, as a core never woken), and lets each other core go, where it
// runs its systems and halts. Waits Linux's 10 s for each to come online, logging any that does not, then Linux's
// bring-up lines.
void smpStartCores(const struct SmpStartSetup *setup);

// From idle, on any core once started: its TSC_ADJUST put back if firmware moved it, at most once a second (Linux's
// tsc_verify_tsc_adjust).
void smpIdleCheck(void);
