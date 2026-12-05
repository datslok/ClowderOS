// The other cores woken through our own trampoline, as Linux's parallel bring-up (docs/architecture/smp.md,
// docs/research/TRAMPOLINE.md): each gets its per-core copy, its GDT and TSS there, its IST stacks and a kernel stack,
// climbs to the kernel and waits for go; then each starts its own systems.
#pragma once

#include "acpi/madt.h"
#include "smp/topology.h"

#include <stddef.h>
#include <stdint.h>

struct SmpWakeSetup {
    // The kernel's top page table, physical, and the CR4 protections the boot core turned on.
    uint64_t pageTable;
    uint64_t cr4;
    // The clock, in ns, for the waits and their timeout: Linux's 10 s.
    uint64_t (*now)(void);
    // The MADT, whose enabled cores are woken; nullptr leaves the boot core alone.
    const struct Madt *madt;
};

// Once the boot core's APIC runs and the trampoline is in place (smp/kernel_trampoline.h): the MADT's enabled cores
// numbered in its order, the boot core 0, as Linux numbers them; the first up to maxcpus woken, primary threads first,
// then their siblings, each waited for Linux's 10 s; the rest, and any the boot core's xAPIC mode cannot name, sent
// INIT and left asleep. Logs how many came and how long they took, and Linux's topology lines over the MADT's cores.
// Returns how many to start never arrived.
size_t smpWakeCores(const struct SmpWakeSetup *setup);

struct SmpStartSetup {
    // Each core's systems (its own NMI state, generator, banks, APIC, timer), run on go; then, in its idle loop before
    // each halt with interrupts off, the scheduler's idle work (sched's, a layer above).
    void (*systems)(void);
    void (*idle)(void);
    // The clock, in ns, and the TSC's rate, for the waits and the warp test's length.
    uint64_t (*now)(void);
    uint64_t tscHz;
    // tsc=reliable: no warp test (smp/tsc_sync.h); test-tsc-sync runs it anyway, for QEMU, whose CPU is never
    // invariant and so always runs reliable.
    bool tscReliable;
    bool tscTest;
};

// Once the boot core's APIC and timers run: logs Linux's "Bringing up secondary CPUs ...", checks each core's TSC
// against its own as Linux's (smp/tsc_sync.h), sends any whose TSC failed INIT (Linux's send_init_sequence: it then
// waits for a STARTUP IPI, as a core never woken), and lets each other core go, where it runs its systems and halts.
// Waits Linux's 10 s for each to come online, logging any that does not, then Linux's bring-up lines.
void smpStartCores(const struct SmpStartSetup *setup);

// From idle, on any core once started: its TSC_ADJUST put back if firmware moved it, at most once a second (Linux's
// tsc_verify_tsc_adjust).
void smpIdleCheck(void);

// The boot core's topology, read by smpWakeCores.
const struct Topology *smpTopology(void);

// Core number's last-level cache ID (smp/topology.h's topologyCacheId), from its own CPUID as it arrived; 0 for a
// core never arrived, or when there was no memory to keep them.
uint32_t smpCacheId(unsigned number);
