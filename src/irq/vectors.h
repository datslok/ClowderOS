// The interrupt vectors past the exceptions (32-255): Linux's numbers (arch/x86/include/asm/irq_vectors.h), and the
// handler each vector runs. Linux's system vectors fill the top, devices start at 0x20 (docs/research/APIC.md).
#pragma once

#include "arch/idt.h"

#include <stddef.h>
#include <stdint.h>

enum : uint8_t {
    VECTOR_FIRST_EXTERNAL = 0x20,
    // The 8259s' lines once moved off the exceptions, Linux's ISA_IRQ_VECTOR(0) and (8).
    VECTOR_ISA_FIRST = 0x30,
    // 32-bit programs' int 0x80, Linux's IA32_SYSCALL_VECTOR: kept out of devices' reach, as Steam's 32-bit parts
    // call the kernel through it.
    VECTOR_IA32_SYSCALL = 0x80,
    // Linux's FIRST_SYSTEM_VECTOR: devices take the vectors below it.
    VECTOR_FIRST_SYSTEM = 0xeb,
    VECTOR_LOCAL_TIMER = 0xec,
    // AMD's deferred machine-check errors, Linux's DEFERRED_ERROR_VECTOR.
    VECTOR_DEFERRED_ERROR = 0xf4,
    // A core's interrupt to itself, Linux's IRQ_WORK_VECTOR; the boot's first self-IPI uses it.
    VECTOR_IRQ_WORK = 0xf6,
    // Stop: the core halts for good, Linux's REBOOT_VECTOR (a panic's and a reboot's stop of the other cores).
    VECTOR_REBOOT = 0xf8,
    // Corrected machine-check errors past a bank's threshold, Intel's CMCI and AMD's counters, Linux's
    // THRESHOLD_APIC_VECTOR.
    VECTOR_THRESHOLD = 0xf9,
    // A function to run for another core, waited for (smp/call.h), Linux's CALL_FUNCTION_VECTOR.
    VECTOR_CALL_FUNCTION = 0xfc,
    // The scheduler's kick (sched/thread.h's runQueueKicked), Linux's RESCHEDULE_VECTOR: a switch asked for, the
    // slice's timer, and the threads on the core's wake list, which Linux before 5.8 also took on this vector.
    VECTOR_RESCHEDULE = 0xfd,
    VECTOR_ERROR = 0xfe,
    // The APIC's spurious interrupt: its low four bits must be 1 on old CPUs, and it never takes an EOI.
    VECTOR_SPURIOUS = 0xff,
};

static_assert((VECTOR_SPURIOUS & 0x0f) == 0x0f);

// Polls of a flag an interrupt sets before a boot check gives up: there is no clock yet, and the interrupt comes
// within a few instructions of interrupts going on; a million pauses are milliseconds.
static constexpr unsigned IRQ_WAIT_POLLS = 1u << 20;

// The vectors in use on one core, a bit each (Linux's irq_matrix, per CPU): 32 bytes.
struct VectorMap {
    uint32_t words[IDT_VECTORS / 32];
};

// The lowest device vector (VECTOR_FIRST_EXTERNAL up to VECTOR_FIRST_SYSTEM, never VECTOR_IA32_SYSCALL) free in each
// of count maps, taken in all of them. An edge line passes its core's map; a level line every core's, as its EOI
// reaches the IOAPICs by vector alone and would end another core's line on the same vector (Managarm's point). The
// vector, or -ENOSPC.
int vectorTake(struct VectorMap *maps, size_t count);

// Gives vector back in each of count maps.
void vectorGive(struct VectorMap *maps, size_t count, unsigned vector);

// Linux's irq_matrix choosing a core: of the count cores' maps, among those eligible (online, and reachable by the
// line), the one with the most free device vectors, the lowest-numbered on a tie, in *core. An edge line takes that
// core's lowest free vector; a level line the lowest free in every map, as vectorTake. The vector, or -ENOSPC when
// no core is eligible or none has one free.
int vectorTakeSpread(struct VectorMap *maps, const bool eligible[], size_t count, bool level, size_t *core);

// The device vectors free in map.
unsigned vectorFreeCount(const struct VectorMap *map);

// Marks count vectors from first in use in map, never handed out: the boot core's 8259 vectors, where a spurious
// IRQ 7 or 15 can still arrive although every line is masked.
void vectorReserve(struct VectorMap *map, unsigned first, unsigned count);

typedef void InterruptHandler(struct InterruptFrame *frame);

// vector's handler from now on (32-255); nullptr takes it back.
void irqSetHandler(unsigned vector, InterruptHandler *handler);

// What a vector without a handler runs, once something can answer it (the APIC: irq/apic.h).
void irqSetUnexpected(InterruptHandler *handler);

// A core's device vectors' handlers (VECTOR_FIRST_EXTERNAL up to VECTOR_FIRST_SYSTEM), Linux's per-CPU vector_irq:
// device vectors are taken per core, so CPU 0's 0x20 and CPU 1's 0x20 are two lines, each with its own handler.
// 1.6 KiB a core.
static constexpr unsigned IRQ_DEVICE_VECTORS = VECTOR_FIRST_SYSTEM - VECTOR_FIRST_EXTERNAL;
struct IrqCoreHandlers {
    InterruptHandler *handler[IRQ_DEVICE_VECTORS];
};

// From now on a device vector's interrupt runs its handler in tables[thisCore()] (count tables, zeroed), never the
// shared table's.
void irqUseCoreHandlers(struct IrqCoreHandlers *tables, size_t count, unsigned (*thisCore)(void));

// Device vector's handler on core (once irqUseCoreHandlers ran); nullptr takes it back. Other cores' are untouched.
void irqSetCoreHandler(size_t core, unsigned vector, InterruptHandler *handler);

// Runs frame's vector's handler (this core's own for a device vector, else the shared one), else the unexpected one:
// true; false when none exists, so the caller reports the interrupt as a fault, as nothing should have raised it.
bool irqDispatch(struct InterruptFrame *frame);
