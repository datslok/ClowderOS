#define LOG_PREFIX "ACPI: "

#include "acpi/acpi.h"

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
    }
    return error;
}

struct AcpiTables *acpiKernelTables(void) {
    return &kernelTables;
}
