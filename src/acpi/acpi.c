#define LOG_PREFIX "ACPI: "

#include "acpi/acpi.h"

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

// The FADT's minor version (offset 131, from revision 5's layout on); 0 in a FADT too short to hold it.
static constexpr size_t FADT_MINOR_VERSION = 131;

// Linux's acpi_support_online_capable: the MADT's Online Capable bit holds from ACPI 6.3, read from the FADT's version,
// as 6.2b firmware wrote MADT revision 45.
static bool onlineCapableHolds(void) {
    struct AcpiTable *fadt = acpiTableFind(&kernelTables, "FACP", 0);
    const uint8_t *bytes = nullptr;
    if (fadt == nullptr || acpiTableMap(&kernelTables, fadt, (const void **)&bytes) != 0) {
        return false;
    }
    uint8_t major = fadt->header.revision;
    uint8_t minor = fadt->header.length > FADT_MINOR_VERSION ? bytes[FADT_MINOR_VERSION] : 0;
    acpiTableUnmap(&kernelTables, bytes);
    return major > 6 || (major == 6 && minor >= 3);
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
        readMadt();
    }
    return error;
}

struct AcpiTables *acpiKernelTables(void) {
    return &kernelTables;
}

const struct Madt *acpiKernelMadt(void) {
    return haveMadt ? &kernelMadt : nullptr;
}
