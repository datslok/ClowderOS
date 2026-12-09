#include "lib/errno.h"
#include "lib/value.h"
#include "speculation/speculation.h"

#include <stddef.h>

struct SpeculationSettings speculationAsked;

// Linux's names and words. Where we differ: "auto" may be written for every one, and a word that only a virtual
// machine's guests or call depth tracking give a meaning (vm, vmexit, ibpb-vmexit, stuff) is refused, so the default
// stays; Linux without them does nearly the same.
#define CHOICES(...)                                                                                                   \
    .type = SETTING_CHOICE, .choices = (const char *const[]){__VA_ARGS__},                                             \
    .choiceCount = sizeof((const char *const[]){__VA_ARGS__}) / sizeof(const char *)

// An empty word is the default, as in Linux's "mitigations=,no_cross_thread".
static int takeMitigation(void *context, const char *word, size_t length) {
    struct SpeculationSettings *settings = context;
    if (valueIs(word, length, "off")) {
        settings->noUserKernel = true;
        settings->noUserUser = true;
        settings->smt = SMT_DEFENCES_OFF;
    } else if (valueIs(word, length, "nosmt")) {
        settings->smt = SMT_DEFENCES_ON;
    } else if (valueIs(word, length, "no_user_kernel")) {
        settings->noUserKernel = true;
    } else if (valueIs(word, length, "no_user_user")) {
        settings->noUserUser = true;
    } else if (valueIs(word, length, "no_cross_thread")) {
        settings->smt = SMT_DEFENCES_OFF;
    } else if (length != 0 && !valueIs(word, length, "auto") && !valueIs(word, length, "no_guest_host") &&
               !valueIs(word, length, "no_guest_guest")) {
        return -EINVAL;
    }
    return 0;
}

static int takeRetbleed(void *context, const char *word, size_t length) {
    struct SpeculationSettings *settings = context;
    if (valueIs(word, length, "nosmt")) {
        settings->retbleedNoSmt = true;
        return 0;
    }
    if (valueIs(word, length, "force")) {
        settings->retbleedForced = true;
        return 0;
    }
    static const char *const CHOSEN[] = {
        [RETBLEED_ASK_AUTO] = "auto",
        [RETBLEED_ASK_OFF] = "off",
        [RETBLEED_ASK_UNRET] = "unret",
        [RETBLEED_ASK_IBPB] = "ibpb",
    };
    for (size_t index = 0; index < sizeof(CHOSEN) / sizeof(CHOSEN[0]); index++) {
        if (valueIs(word, length, CHOSEN[index])) {
            settings->retbleed = (int)index;
            return 0;
        }
    }
    return -EINVAL;
}

// A refused word leaves every setting as it was, so half a line never turns a defence off.
static int setWords(struct SpeculationSettings *settings, const char *value, size_t length, ValueWordTaker take) {
    struct SpeculationSettings changed = *settings;
    int error = valueEachWord(value, length, take, &changed);
    if (error == 0) {
        *settings = changed;
    }
    return error;
}

static int setMitigations(void *variable, const char *value, size_t length) {
    return setWords(variable, value, length, takeMitigation);
}

static int setRetbleed(void *variable, const char *value, size_t length) {
    return setWords(variable, value, length, takeRetbleed);
}

static const struct Setting SPECULATION_SETTINGS[] = {
    {.name = "mitigations", .type = SETTING_HANDLER, .variable = &speculationAsked, .handler = setMitigations},
    {.name = "nospectre_v1", .type = SETTING_PRESET, .variable = &speculationAsked.noSpectreV1, .preset = 1},
    {.name = "nospectre_v2", .type = SETTING_PRESET, .variable = &speculationAsked.noSpectreV2, .preset = 1},
    {.name = "spectre_v2",
     .variable = &speculationAsked.spectreV2,
     CHOICES("auto", "off", "on", "retpoline", "retpoline,generic", "retpoline,lfence", "retpoline,amd", "eibrs",
             "eibrs,lfence", "eibrs,retpoline", "ibrs")},
    {.name = "spectre_v2_user",
     .variable = &speculationAsked.userBranches,
     CHOICES("auto", "off", "on", "prctl", "prctl,ibpb", "seccomp", "seccomp,ibpb")},
    {.name = "retbleed", .type = SETTING_HANDLER, .variable = &speculationAsked, .handler = setRetbleed},
    {.name = "spec_rstack_overflow",
     .variable = &speculationAsked.srso,
     CHOICES("auto", "off", "microcode", "safe-ret", "ibpb")},
    {.name = "nospec_store_bypass_disable",
     .type = SETTING_PRESET,
     .variable = &speculationAsked.noStoreBypass,
     .preset = 1},
    {.name = "spec_store_bypass_disable",
     .variable = &speculationAsked.storeBypass,
     CHOICES("auto", "on", "off", "prctl", "seccomp")},
    {.name = "mds", .variable = &speculationAsked.mds, CHOICES("auto", "off", "full", "full,nosmt")},
    {.name = "tsx_async_abort", .variable = &speculationAsked.taa, CHOICES("auto", "off", "full", "full,nosmt")},
    {.name = "mmio_stale_data", .variable = &speculationAsked.mmio, CHOICES("auto", "off", "full", "full,nosmt")},
    {.name = "reg_file_data_sampling", .variable = &speculationAsked.rfds, CHOICES("auto", "off", "on")},
    {.name = "srbds", .variable = &speculationAsked.srbds, CHOICES("auto", "off", "on")},
    {.name = "gather_data_sampling", .variable = &speculationAsked.gds, CHOICES("auto", "off", "on", "force")},
    {.name = "indirect_target_selection", .variable = &speculationAsked.its, CHOICES("auto", "off", "on", "force")},
    {.name = "spectre_bhi", .variable = &speculationAsked.bhi, CHOICES("auto", "off", "on")},
    // "user" asks for what "on" does without guests.
    {.name = "tsa", .variable = &speculationAsked.tsa, CHOICES("auto", "off", "on", "user")},
};
const struct SettingsTable speculationSettings = SETTINGS_TABLE(SPECULATION_SETTINGS);
