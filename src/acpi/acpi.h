// The kernel's ACPI: its settings and its tables, read once at boot (acpi/tables.h, docs/architecture/acpi.md).
#pragma once

#include "acpi/madt.h"
#include "acpi/tables.h"
#include "settings/settings.h"

// Linux's acpi=: force (the default here, as there is no list of machines to keep it from), off, rsdt.
extern const struct SettingsTable acpiSettings;

// Reads the tables from the RSDP at rsdpPhysical through memory, unless acpi=off, the FADT among them (acpi/fadt.h),
// then the MADT (acpi/madt.h) and the DMAR (acpi/dmar.h), logging what it found or why not.
// The kernel runs on without them, as Linux runs on one core with the 8259 when ACPI is missing: 0, or
// acpiTablesRead's error (-ENODEV when told acpi=off).
int acpiStart(uint64_t rsdpPhysical, const struct AcpiMemory *memory);

// The memory the tables are reached and listed through from now on: acpiStart runs before the buddy, on the early
// allocator; kmalloc takes over once it is up. Blocks had before are never freed through the new one.
void acpiUseMemory(const struct AcpiMemory *memory);

// The kernel's tables: none before acpiStart, or without ACPI.
struct AcpiTables *acpiKernelTables(void);

// The MADT's CPUs and interrupt controllers, or nullptr without a MADT the kernel could read: one core then, no IOAPIC.
const struct Madt *acpiKernelMadt(void);

// The FADT's fixed hardware (the SCI, the legacy devices, the PM timer, the reset register), or nullptr without one.
const struct Fadt *acpiKernelFadt(void);

// Whether a DMAR (Intel's VT-d table, acpi/dmar.h) asks the kernel not to turn x2APIC on; false without one.
bool acpiX2apicOptOut(void);
