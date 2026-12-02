// The IOAPICs (docs/research/APIC.md): the chips that carry device lines (GSIs) to the cores' APICs. Registered from
// the MADT with Linux's checks and log line (mp_register_ioapic), cleared as Linux's clear_IO_APIC, the ISA lines
// mapped to GSIs from the MADT's overrides by Linux's rules (acpi/boot.c). Pure, over a register table, so the tests
// run it on a fake chip. Cost: nothing at idle; one mapping a chip.
//
// A chip's register window is select-then-access, so two cores at once would read or write each other's register:
// each pin change holds the chip's lock with interrupts off (Linux's ioapic_lock, one for all chips; one a chip costs
// the same and lets two chips change at once).
#pragma once

#include "acpi/madt.h"
#include "arch/spinlock.h"

#include <stddef.h>
#include <stdint.h>

// The registers behind the window: ID (bits 24-31), version (bits 0-7, the last entry's index in 16-23), arbitration,
// then two a pin, its entry's low and high words.
enum : uint8_t {
    IOAPIC_REGISTER_ID = 0,
    IOAPIC_REGISTER_VERSION = 1,
    IOAPIC_REGISTER_ARBITRATION = 2,
    IOAPIC_REGISTER_TABLE = 0x10,
};

// An entry's low word shares the LVT's bits (arch/apic.h: vector, delivery, polarity, trigger, mask); these are its
// own. The destination APIC ID is the high word's top byte.
static constexpr uint32_t IOAPIC_DELIVERY_MASK = 0x700;
static constexpr uint32_t IOAPIC_DELIVERY_SMI = 0x200;
static constexpr uint32_t IOAPIC_REMOTE_IRR = 1u << 14;
static constexpr unsigned IOAPIC_DESTINATION_SHIFT = 24;

// From this version on the chip has the EOI register (PCI 2.2); older ones are ended by flipping the trigger.
static constexpr uint8_t IOAPIC_VERSION_EOI = 0x20;

// How a chip's registers are reached: through its window in the kernel, a fake in the tests.
struct IoApicOps {
    uint32_t (*read)(void *context, uint8_t reg);
    void (*write)(void *context, uint8_t reg, uint32_t value);
    // Ends a level line's interrupt on vector: the EOI register, version IOAPIC_VERSION_EOI and up.
    void (*eoi)(void *context, uint8_t vector);
};

// The kernel's ops: their context is the register window (select at 0, data at 0x10, EOI at 0x40), mapped uncached.
extern const struct IoApicOps ioApicWindowOps;

// The window's bytes, to its EOI register's end.
static constexpr uint64_t IOAPIC_WINDOW_SIZE = 0x44;

struct IoApic {
    struct SpinLock lock;
    const struct IoApicOps *ops;
    void *context;
    uint32_t address;
    uint32_t gsiBase;
    uint32_t gsiEnd;
    uint8_t id;
    uint8_t version;
};

// The chips registered, in the caller's storage of capacity entries.
struct IoApicSet {
    struct IoApic *chips;
    size_t count;
    size_t capacity;
};

// How a chip's window is mapped and taken back.
struct IoApicAccess {
    const struct IoApicOps *ops;
    // The window at physical: 0 and its address, or an error.
    int (*map)(uint64_t physical, void **window);
    void (*unmap)(const void *window);
};

// Linux's mp_register_ioapic: refused, with Linux's warning, for a zero address (-EINVAL), an address taken
// (-EEXIST), a set full or a GSI range overlapping another's (-ENOSPC; Linux misses a range containing another, we
// do not), registers reading all ones (-ENODEV); or the map's error. The MADT's ID kept when free, else the chip's own,
// else the first free one written to it (io_apic_unique_id). Logged as Linux: "IOAPIC[%d]: apic_id %d, version %d,
// address 0x%x, GSI %d-%d".
int ioApicRegister(struct IoApicSet *set, const struct MadtIoApic *entry, const struct IoApicAccess *access);

// Linux's clear_IO_APIC, as firmware may leave pins on: every pin but SMI ones masked, a remote IRR left set cleared,
// then the entry only masked. "Unable to reset IRR for apic: %d, pin :%d" when the IRR stays.
void ioApicClear(struct IoApic *chip);

// The chip holding gsi and its pin there; nullptr, and Linux's "ERROR: Unable to locate IOAPIC for GSI %d", without.
struct IoApic *ioApicFind(const struct IoApicSet *set, uint32_t gsi, unsigned *pin);

// Where a pin's interrupt goes, and how its line signals.
struct IoApicRoute {
    uint8_t vector;
    // A physical APIC ID: 8 bits, as CPUs with bigger ones are refused until interrupt remapping (irq/apic.h).
    uint8_t destination;
    bool level;
    bool activeLow;
};

// The pin's entry, fixed delivery in physical mode, masked; the high word written first, so the low word's mask
// guards a half-written entry (Linux's __ioapic_write_entry).
void ioApicSetRoute(struct IoApic *chip, unsigned pin, const struct IoApicRoute *route);

// The pin masked or unmasked, its low word alone; after masking the entry is read back, as the chip may still send
// an interrupt until a read orders the write (Managarm).
void ioApicMask(struct IoApic *chip, unsigned pin, bool masked);

// Ends a level pin's interrupt on vector at the chip: its EOI register, or on chips before it the trigger flipped to
// edge and back while masked (Linux's __eoi_ioapic_pin).
void ioApicEndLevel(struct IoApic *chip, unsigned pin, uint8_t vector);

// A line's GSI and how it signals.
struct IoApicLine {
    uint32_t gsi;
    bool level;
    bool activeLow;
};

static constexpr unsigned IOAPIC_ISA_LINES = 16;
// An ISA line whose GSI an override gave to another line.
static constexpr uint32_t IOAPIC_NO_GSI = UINT32_MAX;
// No SCI: no FADT, or a hardware-reduced one.
static constexpr int IOAPIC_NO_SCI = -1;

// The ISA lines' GSIs, and the SCI's line.
struct IoApicIsa {
    struct IoApicLine lines[IOAPIC_ISA_LINES];
    bool hasSci;
    struct IoApicLine sci;
};

// Linux's ISA mapping: each line its own GSI, edge, active high; then each MADT override in order. The SCI's line
// (sci, the FADT's) defaults to level, active low, with or without an override (acpi_sci_ioapic_setup); an override
// of IRQ 0 to level is made edge ("HUGE increase of timer interrupts"); one from IRQ 16 or above is refused ("Invalid
// bus_irq %u for legacy override") unless it is the SCI's; a GSI an override takes is no longer its own ISA line's.
// The reserved polarity and trigger are warned of, here once, and read as Linux reads them: low and level.
void ioApicIsaBuild(struct IoApicIsa *isa, const struct MadtOverride *overrides, size_t count, int sci);
