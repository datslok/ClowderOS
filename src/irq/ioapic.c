#include "irq/ioapic.h"

#include "arch/apic.h"
#include "lib/errno.h"
#include "log/log.h"

// The window's registers (Linux's struct io_apic): 32-bit accesses only.
enum {
    WINDOW_SELECT = 0x00,
    WINDOW_DATA = 0x10,
    WINDOW_EOI = 0x40,
};

static volatile uint32_t *windowRegister(void *window, unsigned offset) {
    return (volatile uint32_t *)((char *)window + offset);
}

static uint32_t windowRead(void *window, uint8_t reg) {
    *windowRegister(window, WINDOW_SELECT) = reg;
    return *windowRegister(window, WINDOW_DATA);
}

static void windowWrite(void *window, uint8_t reg, uint32_t value) {
    *windowRegister(window, WINDOW_SELECT) = reg;
    *windowRegister(window, WINDOW_DATA) = value;
}

static void windowEoi(void *window, uint8_t vector) {
    *windowRegister(window, WINDOW_EOI) = vector;
}

const struct IoApicOps ioApicWindowOps = {.read = windowRead, .write = windowWrite, .eoi = windowEoi};

static uint32_t chipRead(const struct IoApic *chip, uint8_t reg) {
    return chip->ops->read(chip->context, reg);
}

static void chipWrite(const struct IoApic *chip, uint8_t reg, uint32_t value) {
    chip->ops->write(chip->context, reg, value);
}

static uint8_t lowRegister(unsigned pin) {
    return (uint8_t)(IOAPIC_REGISTER_TABLE + 2 * pin);
}

static uint64_t readEntry(const struct IoApic *chip, unsigned pin) {
    uint64_t low = chipRead(chip, lowRegister(pin));
    return (uint64_t)chipRead(chip, lowRegister(pin) + 1) << 32 | low;
}

// High word first: the low word's mask guards the rest (Linux's __ioapic_write_entry).
static void writeEntry(const struct IoApic *chip, unsigned pin, uint64_t entry) {
    chipWrite(chip, lowRegister(pin) + 1, (uint32_t)(entry >> 32));
    chipWrite(chip, lowRegister(pin), (uint32_t)entry);
}

// Low word first: the mask goes up before the destination changes (Linux's ioapic_mask_entry).
static void writeMaskedOnly(const struct IoApic *chip, unsigned pin) {
    chipWrite(chip, lowRegister(pin), APIC_LVT_MASKED);
    chipWrite(chip, lowRegister(pin) + 1, 0);
}

static unsigned pinCount(const struct IoApic *chip) {
    return chip->gsiEnd - chip->gsiBase + 1;
}

static bool idUsed(const struct IoApicSet *set, uint8_t id) {
    for (size_t i = 0; i < set->count; i++) {
        if (set->chips[i].id == id) {
            return true;
        }
    }
    return false;
}

// Linux's io_apic_unique_id on 64-bit.
static uint8_t uniqueId(const struct IoApicSet *set, const struct IoApic *chip, uint8_t wanted) {
    if (!idUsed(set, wanted)) {
        return wanted;
    }
    uint32_t reg = chipRead(chip, IOAPIC_REGISTER_ID);
    uint8_t own = (uint8_t)(reg >> 24);
    if (!idUsed(set, own)) {
        logDebug("IOAPIC[%zu]: Using reg apic_id %u instead of %u", set->count, (unsigned)own, (unsigned)wanted);
        return own;
    }
    unsigned free = 0;
    while (idUsed(set, (uint8_t)free)) {
        free++;
    }
    chipWrite(chip, IOAPIC_REGISTER_ID, (reg & 0x00ffffff) | free << 24);
    uint8_t kept = (uint8_t)(chipRead(chip, IOAPIC_REGISTER_ID) >> 24);
    if (kept != free) {
        // Linux's BUG_ON: a chip ignoring the write still works, with an ID shared.
        logWarning("IOAPIC[%zu]: apic_id %u written, the chip kept %u", set->count, free, (unsigned)kept);
    }
    return kept;
}

static int checkAddress(const struct IoApicSet *set, uint32_t address) {
    if (address == 0) {
        logWarning("Bogus (zero) I/O APIC address found, skipping!");
        return -EINVAL;
    }
    for (size_t i = 0; i < set->count; i++) {
        if (set->chips[i].address == address) {
            logWarning("address %#x conflicts with IOAPIC%zu", address, i);
            return -EEXIST;
        }
    }
    if (set->count >= set->capacity) {
        logWarning("Max # of I/O APICs (%zu) exceeded (found %zu), skipping", set->capacity, set->count);
        return -ENOSPC;
    }
    return 0;
}

// Linux's bad_ioapic_register: nothing answers at the address.
static bool answers(const struct IoApic *chip) {
    uint32_t id = chipRead(chip, IOAPIC_REGISTER_ID);
    uint32_t version = chipRead(chip, IOAPIC_REGISTER_VERSION);
    uint32_t arbitration = chipRead(chip, IOAPIC_REGISTER_ARBITRATION);
    if (id == UINT32_MAX && version == UINT32_MAX && arbitration == UINT32_MAX) {
        logWarning("I/O APIC %#x registers return all ones, skipping!", chip->address);
        return false;
    }
    return true;
}

static bool rangeFree(const struct IoApicSet *set, const struct IoApic *chip) {
    for (size_t i = 0; i < set->count; i++) {
        const struct IoApic *other = &set->chips[i];
        if (chip->gsiBase <= other->gsiEnd && other->gsiBase <= chip->gsiEnd) {
            logWarning("GSI range [%u-%u] for new IOAPIC conflicts with GSI[%u-%u]", chip->gsiBase, chip->gsiEnd,
                       other->gsiBase, other->gsiEnd);
            return false;
        }
    }
    return true;
}

int ioApicRegister(struct IoApicSet *set, const struct MadtIoApic *entry, const struct IoApicAccess *access) {
    int error = checkAddress(set, entry->address);
    if (error != 0) {
        return error;
    }
    struct IoApic chip = {.ops = access->ops, .address = entry->address, .gsiBase = entry->gsiBase};
    error = access->map(entry->address, &chip.context);
    if (error != 0) {
        return error;
    }
    if (!answers(&chip)) {
        access->unmap(chip.context);
        return -ENODEV;
    }
    uint32_t version = chipRead(&chip, IOAPIC_REGISTER_VERSION);
    chip.version = (uint8_t)version;
    chip.gsiEnd = entry->gsiBase + (version >> 16 & 0xff);
    if (!rangeFree(set, &chip)) {
        access->unmap(chip.context);
        return -ENOSPC;
    }
    chip.id = uniqueId(set, &chip, entry->id);
    set->chips[set->count] = chip;
    logInfo("IOAPIC[%zu]: apic_id %u, version %u, address %#x, GSI %u-%u", set->count, (unsigned)chip.id,
            (unsigned)chip.version, chip.address, chip.gsiBase, chip.gsiEnd);
    set->count++;
    return 0;
}

// The chip's lock held.
static void endLevel(const struct IoApic *chip, unsigned pin, uint8_t vector) {
    if (chip->version >= IOAPIC_VERSION_EOI) {
        chip->ops->eoi(chip->context, vector);
        return;
    }
    uint64_t entry = readEntry(chip, pin);
    writeEntry(chip, pin, (entry | APIC_LVT_MASKED) & ~(uint64_t)APIC_LEVEL_TRIGGERED);
    writeEntry(chip, pin, entry);
}

// The EOI register is one store, no select, so a level interrupt's end takes no lock on chips that have it.
void ioApicEndLevel(struct IoApic *chip, unsigned pin, uint8_t vector) {
    if (chip->version >= IOAPIC_VERSION_EOI) {
        chip->ops->eoi(chip->context, vector);
        return;
    }
    uint64_t flags = spinLockIrqSave(&chip->lock);
    endLevel(chip, pin, vector);
    spinUnlockIrqRestore(&chip->lock, flags);
}

// Linux's clear_IO_APIC_pin, the chip's lock held: true when the remote IRR stays set.
static bool clearPin(const struct IoApic *chip, unsigned pin) {
    uint64_t entry = readEntry(chip, pin);
    if ((entry & IOAPIC_DELIVERY_MASK) == IOAPIC_DELIVERY_SMI) {
        return false;
    }
    if ((entry & APIC_LVT_MASKED) == 0) {
        entry |= APIC_LVT_MASKED;
        writeEntry(chip, pin, entry);
        entry = readEntry(chip, pin);
    }
    if ((entry & IOAPIC_REMOTE_IRR) != 0) {
        // Only a level entry's remote IRR is cleared by an EOI.
        if ((entry & APIC_LEVEL_TRIGGERED) == 0) {
            entry |= APIC_LEVEL_TRIGGERED;
            writeEntry(chip, pin, entry);
        }
        endLevel(chip, pin, (uint8_t)(entry & APIC_VECTOR_MASK));
    }
    writeMaskedOnly(chip, pin);
    return (readEntry(chip, pin) & IOAPIC_REMOTE_IRR) != 0;
}

// The lock a pin at a time, and the log outside it, so no core waits long on the chip.
void ioApicClear(struct IoApic *chip) {
    for (unsigned pin = 0; pin < pinCount(chip); pin++) {
        uint64_t flags = spinLockIrqSave(&chip->lock);
        bool stuck = clearPin(chip, pin);
        spinUnlockIrqRestore(&chip->lock, flags);
        if (stuck) {
            logError("Unable to reset IRR for apic: %u, pin :%u", (unsigned)chip->id, pin);
        }
    }
}

struct IoApic *ioApicFind(const struct IoApicSet *set, uint32_t gsi, unsigned *pin) {
    for (size_t i = 0; i < set->count; i++) {
        struct IoApic *chip = &set->chips[i];
        if (gsi >= chip->gsiBase && gsi <= chip->gsiEnd) {
            *pin = gsi - chip->gsiBase;
            return chip;
        }
    }
    logError("ERROR: Unable to locate IOAPIC for GSI %u", gsi);
    return nullptr;
}

void ioApicSetRoute(struct IoApic *chip, unsigned pin, const struct IoApicRoute *route) {
    uint32_t low = route->vector | APIC_DELIVERY_FIXED | APIC_LVT_MASKED;
    if (route->level) {
        low |= APIC_LEVEL_TRIGGERED;
    }
    if (route->activeLow) {
        low |= APIC_ACTIVE_LOW;
    }
    uint64_t flags = spinLockIrqSave(&chip->lock);
    writeEntry(chip, pin, (uint64_t)route->destination << (32 + IOAPIC_DESTINATION_SHIFT) | low);
    spinUnlockIrqRestore(&chip->lock, flags);
}

void ioApicMask(struct IoApic *chip, unsigned pin, bool masked) {
    uint64_t flags = spinLockIrqSave(&chip->lock);
    uint32_t low = chipRead(chip, lowRegister(pin));
    chipWrite(chip, lowRegister(pin), masked ? low | APIC_LVT_MASKED : low & ~APIC_LVT_MASKED);
    if (masked) {
        chipRead(chip, lowRegister(pin));
    }
    spinUnlockIrqRestore(&chip->lock, flags);
}

// The MPS INTI flags (ACPI's Table 5.26), as Linux's irq_active_low and irq_is_level read them for the ISA bus:
// conforming is ISA's edge and active high; the reserved value 2 is warned of and read as low or level.
enum : uint16_t {
    FLAGS_CONFORMING = 0,
    FLAGS_RESERVED = 2,
};

static bool activeLow(uint16_t flags) {
    uint16_t polarity = flags & MADT_POLARITY_MASK;
    if (polarity == FLAGS_RESERVED) {
        logWarning("IOAPIC: Invalid polarity: 2, defaulting to low");
    }
    return polarity == FLAGS_RESERVED || polarity == 3;
}

static bool level(uint16_t flags) {
    uint16_t trigger = (flags & MADT_TRIGGER_MASK) >> 2;
    if (trigger == FLAGS_RESERVED) {
        logWarning("IOAPIC: Invalid trigger mode 2 defaulting to level");
    }
    return trigger == FLAGS_RESERVED || trigger == 3;
}

// Linux's acpi_sci_ioapic_setup: a conforming SCI is level and active low.
static uint16_t sciFlags(uint16_t flags) {
    if ((flags & MADT_TRIGGER_MASK) == FLAGS_CONFORMING) {
        flags |= 3 << 2;
    }
    if ((flags & MADT_POLARITY_MASK) == FLAGS_CONFORMING) {
        flags |= 3;
    }
    return flags;
}

// Linux's mp_override_legacy_irq.
static void overrideIsa(struct IoApicIsa *isa, unsigned irq, uint16_t flags, uint32_t gsi) {
    if (irq >= IOAPIC_ISA_LINES) {
        logWarning("Invalid bus_irq %u for legacy override", irq);
        return;
    }
    bool isLevel = level(flags);
    if (irq == 0) {
        isLevel = false;
    }
    if (gsi < IOAPIC_ISA_LINES && isa->lines[gsi].gsi == gsi) {
        isa->lines[gsi].gsi = IOAPIC_NO_GSI;
    }
    isa->lines[irq] = (struct IoApicLine){.gsi = gsi, .level = isLevel, .activeLow = activeLow(flags)};
}

static void setSci(struct IoApicIsa *isa, unsigned irq, uint16_t flags, uint32_t gsi) {
    flags = sciFlags(flags);
    isa->hasSci = true;
    if (irq < IOAPIC_ISA_LINES) {
        overrideIsa(isa, irq, flags, gsi);
        isa->sci = isa->lines[irq];
        return;
    }
    isa->sci = (struct IoApicLine){.gsi = gsi, .level = level(flags), .activeLow = activeLow(flags)};
}

void ioApicIsaBuild(struct IoApicIsa *isa, const struct MadtOverride *overrides, size_t count, int sci) {
    *isa = (struct IoApicIsa){0};
    for (unsigned irq = 0; irq < IOAPIC_ISA_LINES; irq++) {
        isa->lines[irq] = (struct IoApicLine){.gsi = irq};
    }
    for (size_t i = 0; i < count; i++) {
        const struct MadtOverride *override = &overrides[i];
        if (override->sourceIrq == sci) {
            setSci(isa, override->sourceIrq, override->flags, override->gsi);
        } else {
            overrideIsa(isa, override->sourceIrq, override->flags, override->gsi);
        }
    }
    if (sci != IOAPIC_NO_SCI && !isa->hasSci) {
        setSci(isa, (unsigned)sci, FLAGS_CONFORMING, (uint32_t)sci);
    }
}
