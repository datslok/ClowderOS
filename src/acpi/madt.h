// ACPI's MADT (5.2.12): the CPUs, IOAPICs, interrupt source overrides and NMI wiring, read by Linux's rules
// (arch/x86/kernel/acpi/boot.c) and logged as Linux logs them (docs/architecture/acpi.md). Pure: the table's bytes in,
// our own structs out, so the tests build MADTs by hand. The overrides' flags are kept as the firmware wrote them:
// Linux's fixes to them (IRQ 0's trigger, the SCI's) belong to the IOAPIC's routing.
#pragma once

#include "acpi/tables.h"

#include <stddef.h>
#include <stdint.h>

// A local NMI entry's ACPI ID when it names every CPU: 0xff in a local APIC entry, 0xffffffff in an x2APIC one.
static constexpr uint32_t MADT_ALL_CPUS = 0xffffffff;

// The MPS INTI flags (Table 5.26): polarity in bits 0-1, trigger in bits 2-3, the rest reserved.
static constexpr uint16_t MADT_POLARITY_MASK = 0x3;
static constexpr uint16_t MADT_TRIGGER_MASK = 0xc;

struct MadtCpu {
    uint32_t apicId;
    uint32_t acpiId;
    // Present now; a CPU not enabled can come later (hotplug).
    bool enabled;
};

struct MadtIoApic {
    uint8_t id;
    uint32_t address;
    uint32_t gsiBase;
};

struct MadtOverride {
    uint8_t bus;
    uint8_t sourceIrq;
    uint32_t gsi;
    uint16_t flags;
};

struct MadtNmiSource {
    uint16_t flags;
    uint32_t gsi;
};

struct MadtLocalNmi {
    uint32_t acpiId;
    uint16_t flags;
    uint8_t lint;
};

// What decides whether a disabled CPU may come later, as Linux's acpi_is_processor_usable: from ACPI 6.3 (the FADT's
// version) the Online Capable bit; before, only under a hypervisor, as QEMU lists its hotplug CPUs disabled.
struct MadtRules {
    bool onlineCapable;
    bool hypervisor;
};

struct Madt {
    uint64_t localApicAddress;
    // Two 8259s are present, to be masked once the APIC is on.
    bool pcatCompat;
    // In the MADT's order, each APIC ID once.
    struct MadtCpu *cpus;
    size_t cpuCount;
    size_t enabledCount;
    struct MadtIoApic *ioApics;
    size_t ioApicCount;
    struct MadtOverride *overrides;
    size_t overrideCount;
    struct MadtNmiSource *nmiSources;
    size_t nmiSourceCount;
    struct MadtLocalNmi *localNmis;
    size_t localNmiCount;
    // The one block every list lies in.
    void *block;
};

// Reads the MADT's length bytes, checking every entry's length first (none 0, none past the end, none shorter than
// its type's structure), and logs it as Linux. 0; -EINVAL for a broken MADT, refused whole and logged, as Linux refuses
// it; -ENOMEM. madt is set whatever the outcome, so madtFree can always follow.
int madtRead(struct Madt *madt, const uint8_t *bytes, size_t length, const struct MadtRules *rules,
             const struct AcpiMemory *memory);

void madtFree(struct Madt *madt, const struct AcpiMemory *memory);
