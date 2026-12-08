#include "mm/pti.h"

#include "arch/apic.h"

#include <stddef.h>

enum PtiMode { PTI_AUTO, PTI_OFF, PTI_ON };

static int ptiMode = PTI_AUTO;

static const char *const PTI_MODES[] = {[PTI_AUTO] = "auto", [PTI_OFF] = "off", [PTI_ON] = "on"};

static const struct Setting PTI_SETTINGS[] = {
    {.name = "pti",
     .type = SETTING_CHOICE,
     .variable = &ptiMode,
     .choices = PTI_MODES,
     .choiceCount = sizeof(PTI_MODES) / sizeof(PTI_MODES[0])},
    {.name = "nopti", .type = SETTING_PRESET, .variable = &ptiMode, .preset = PTI_OFF},
};
const struct SettingsTable ptiSettings = SETTINGS_TABLE(PTI_SETTINGS);

// Linux's NO_SPECULATION Atoms of family 6: Bonnell, Bonnell MID, Saltwell MID, Saltwell tablet, Saltwell. Its other
// such CPUs are 32-bit.
static constexpr unsigned ATOM_FAMILY = 6;
static constexpr unsigned ATOMS_IN_ORDER[] = {0x1c, 0x26, 0x27, 0x35, 0x36};

static bool isAtomInOrder(const struct PtiCpu *cpu) {
    if (cpu->vendor != CPU_VENDOR_INTEL || cpu->family != ATOM_FAMILY) {
        return false;
    }
    for (size_t index = 0; index < sizeof(ATOMS_IN_ORDER) / sizeof(ATOMS_IN_ORDER[0]); index++) {
        if (cpu->model == ATOMS_IN_ORDER[index]) {
            return true;
        }
    }
    return false;
}

bool ptiCpuHasMeltdown(const struct PtiCpu *cpu) {
    if (cpu->vendor == CPU_VENDOR_AMD || cpu->vendor == CPU_VENDOR_HYGON || isAtomInOrder(cpu)) {
        return false;
    }
    return (cpu->archCapabilities & ARCH_CAPABILITIES_RDCL_NO) == 0;
}

bool ptiWanted(struct Log *log, const struct PtiCpu *cpu) {
    bool needed = ptiCpuHasMeltdown(cpu);
    if (ptiMode == PTI_OFF && needed) {
        logWriteTo(log, LOG_INFO, "Kernel/User page tables isolation: disabled on command line.");
    }
    if (ptiMode == PTI_ON && !needed) {
        logWriteTo(log, LOG_INFO, "Kernel/User page tables isolation: force enabled on command line.");
    }
    return ptiMode == PTI_ON || (ptiMode == PTI_AUTO && needed);
}
