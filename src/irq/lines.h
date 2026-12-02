// The kernel's IOAPIC lines (docs/research/APIC.md): the chips the MADT lists, registered and cleared at boot, the
// ISA lines' GSIs from its overrides, and lines routed to a vector on the boot core, masked until their driver asks.
// Cost: nothing at idle; one mapping and 32 bytes a chip, 32 bytes a core for its vectors.
#pragma once

#include "acpi/madt.h"
#include "irq/ioapic.h"
#include "irq/vectors.h"
#include "log/serial.h"

#include <stdint.h>

// What the lines need from the rest of the boot.
struct IrqLinesStartup {
    // nullptr without one: no IOAPIC then, as on a machine without ACPI.
    const struct Madt *madt;
    // The FADT's SCI, or IOAPIC_NO_SCI.
    int sci;
    // Maps a chip's register window, uncached: 0 and its address, or an error.
    int (*map)(uint64_t physical, void **window);
    void (*unmap)(const void *window);
};

// Registers every IOAPIC the MADT lists (refusals logged as Linux logs them), clears each, builds the ISA table.
void irqLinesStart(const struct IrqLinesStartup *startup);

// A routed line: its chip and pin, its vector on the boot core, how it signals.
struct IrqLine {
    const struct IoApic *chip;
    unsigned pin;
    uint32_t gsi;
    uint8_t vector;
    bool level;
};

// ISA line isaIrq through the ISA table to its GSI, a vector free on the boot core running handler, routed there
// masked. 0; -EINVAL past the ISA lines; -ENOENT when the line has no GSI or no chip holds it; -ENOSPC without a
// free vector. The vector comes from the boot core's map alone, level lines' too, while it is the only core running:
// the step starting the others gives level lines a vector free on every core.
int irqLineTakeIsa(unsigned isaIrq, InterruptHandler *handler, struct IrqLine *line);

// Masked, its handler and vector given back.
void irqLineGive(struct IrqLine *line);

void irqLineMask(const struct IrqLine *line, bool masked);

// Ends the line's interrupt, from its handler: the APIC's EOI, which a level line's chip hears by its vector; and the
// chip's own EOI when the core took a level line as edge (an 82093AA erratum), as Linux's ioapic_ack_level.
void irqLineEnd(const struct IrqLine *line);

// COM1's transmitter-empty interrupt on ISA IRQ 4, taken once with interrupts on for a moment, then all of it
// undone: the chip, the ISA table, the vector and the EOI proven together. Logged either way; nothing without a
// working port or an IOAPIC.
void irqLinesCheckSerial(struct SerialPort *port);
