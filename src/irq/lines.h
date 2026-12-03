// The kernel's IOAPIC lines (docs/research/APIC.md): the chips the MADT lists, registered and cleared at boot, the
// ISA lines' GSIs from its overrides, and lines routed to a vector on the online core with the most free, masked
// until their driver asks. Cost: nothing at idle; one mapping and 32 bytes a chip, 40 bytes a core.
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
    // The cores there can ever be (smp's possible count), a vector map each.
    size_t cores;
};

// Makes a vector map a core, the boot core's 8259 vectors reserved, and marks the boot core online; then registers
// every IOAPIC the MADT lists (refusals logged as Linux logs them), clears each, builds the ISA table.
void irqLinesStart(const struct IrqLinesStartup *startup);

// Core number (APIC ID apicId) takes device lines from now on, once its APIC runs: only if the IOAPIC can name it,
// an 8-bit physical destination below the broadcast 0xff without interrupt remapping.
void irqLinesCoreOnline(unsigned number, uint32_t apicId);

// A routed line: its chip and pin, its core and vector there, how it signals.
struct IrqLine {
    struct IoApic *chip;
    unsigned pin;
    uint32_t gsi;
    size_t core;
    uint8_t vector;
    bool level;
};

// ISA line isaIrq through the ISA table to its GSI, on the online core with the most free vectors (vectorTakeSpread:
// a level line's vector free on every core), running handler, routed there masked. 0; -EINVAL past the ISA lines;
// -ENOENT when the line has no GSI or no chip holds it; -ENOSPC without a free vector.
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
