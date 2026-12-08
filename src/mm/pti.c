#include "mm/pti.h"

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

bool ptiWanted(struct Log *log, bool meltdown, bool kernelDefended) {
    int mode = ptiMode == PTI_AUTO && !kernelDefended ? PTI_OFF : ptiMode;
    if (mode == PTI_OFF && meltdown) {
        logWriteTo(log, LOG_INFO, "Kernel/User page tables isolation: disabled on command line.");
    }
    if (mode == PTI_ON && !meltdown) {
        logWriteTo(log, LOG_INFO, "Kernel/User page tables isolation: force enabled on command line.");
    }
    return mode == PTI_ON || (mode == PTI_AUTO && meltdown);
}
