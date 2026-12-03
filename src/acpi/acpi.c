#define LOG_PREFIX "ACPI: "

#include "acpi/acpi.h"

#include "acpi/dmar.h"
#include "arch/cpu.h"
#include "lib/errno.h"
#include "log/log.h"

enum AcpiChoice { ACPI_FORCE, ACPI_OFF, ACPI_RSDT };
static const char *const ACPI_CHOICES[] = {"force", "off", "rsdt"};
static int acpiChoice;
static const struct Setting ACPI_SETTINGS[] = {
    {.name = "acpi",
     .type = SETTING_CHOICE,
     .variable = &acpiChoice,
     .choices = ACPI_CHOICES,
     .choiceCount = sizeof(ACPI_CHOICES) / sizeof(ACPI_CHOICES[0])},
};
const struct SettingsTable acpiSettings = SETTINGS_TABLE(ACPI_SETTINGS);

static struct AcpiTables kernelTables;
static struct Madt kernelMadt;
static bool haveMadt;
static struct Dmar kernelDmar;
static bool haveDmar;

// Linux's acpi_support_online_capable: the MADT's Online Capable bit holds from ACPI 6.3, read from the FADT's version,
// as 6.2b firmware wrote MADT revision 45.
static bool onlineCapableHolds(void) {
    return kernelTables.haveFadt && fadtAtLeast(&kernelTables.fadt, 6, 3);
}

// The CPUs and interrupt controllers; without a MADT the kernel runs on one core, as Linux.
static void readMadt(void) {
    struct AcpiTable *table = acpiTableFind(&kernelTables, "APIC", 0);
    if (table == nullptr) {
        logWarning("no MADT: one CPU, no IOAPIC");
        return;
    }
    const struct MadtRules rules = {.onlineCapable = onlineCapableHolds(), .hypervisor = cpuHas(CPU_HYPERVISOR)};
    const uint8_t *bytes = nullptr;
    int error = acpiTableMap(&kernelTables, table, (const void **)&bytes);
    if (error != 0) {
        logWarning("MADT not mapped (error %d): one CPU, no IOAPIC", error);
        return;
    }
    haveMadt = madtRead(&kernelMadt, bytes, table->header.length, &rules, &kernelTables.memory) == 0;
    acpiTableUnmap(&kernelTables, bytes);
}

// Intel's VT-d table, for its x2APIC opt-out; most machines without VT-d have none, said nothing of.
static void readDmar(void) {
    struct AcpiTable *table = acpiTableFind(&kernelTables, "DMAR", 0);
    if (table == nullptr) {
        return;
    }
    const uint8_t *bytes = nullptr;
    int error = acpiTableMap(&kernelTables, table, (const void **)&bytes);
    if (error != 0) {
        logWarning("DMAR not mapped (error %d)", error);
        return;
    }
    haveDmar = dmarRead(&kernelDmar, bytes, table->header.length) == 0;
    acpiTableUnmap(&kernelTables, bytes);
}

int acpiStart(uint64_t rsdpPhysical, const struct AcpiMemory *memory) {
    kernelTables = (struct AcpiTables){.memory = *memory};
    if (acpiChoice == ACPI_OFF) {
        logInfo("tables not read: acpi=off");
        return -ENODEV;
    }
    int error = acpiTablesRead(&kernelTables, memory, rsdpPhysical, acpiChoice == ACPI_RSDT);
    if (error == -ENODEV) {
        logWarning("no RSDP from the boot loader: no ACPI tables");
    } else if (error != 0) {
        logWarning("no ACPI tables (error %d)", error);
    } else {
        // Linux's order: acpi_boot_init parses the FADT before the MADT.
        if (kernelTables.haveFadt) {
            fadtLog(&kernelTables.fadt);
        }
        readMadt();
        readDmar();
    }
    return error;
}

void acpiUseMemory(const struct AcpiMemory *memory) {
    kernelTables.memory = *memory;
}

struct AcpiTables *acpiKernelTables(void) {
    return &kernelTables;
}

const struct Madt *acpiKernelMadt(void) {
    return haveMadt ? &kernelMadt : nullptr;
}

const struct Fadt *acpiKernelFadt(void) {
    return kernelTables.haveFadt ? &kernelTables.fadt : nullptr;
}

bool acpiX2apicOptOut(void) {
    return haveDmar && (kernelDmar.flags & DMAR_X2APIC_OPT_OUT) != 0;
}
