#include "init/patch.h"

#include "arch/cpu.h"
#include "arch/sections.h"
#include "lib/format.h"
#define LOG_PREFIX "patch: "
#include "log/log.h"
#include "log/panic.h"
#include "mm/layout.h"

static const char *const FEATURE_NAMES[PATCH_FEATURES] = {
    [PATCH_SMAP] = "CLAC and STAC",
    [PATCH_FENCE_SWAPGS_USER] = "LFENCE after swapgs",
    [PATCH_FENCE_SWAPGS_KERNEL] = "LFENCE where swapgs is skipped",
    [PATCH_VERW] = "VERW before user mode",
};

static uint32_t patchedFeatures;
static int patchedPlaces;

// Apart from patchHolds, which corrects an instruction's distance as the writing did, so would miss one corrected
// wrong.
static bool verwReachesItsWord(const struct PatchCode *code) {
    if ((code->features >> PATCH_VERW & 1) == 0) {
        return true;
    }
    for (size_t index = 0; index < code->count; index++) {
        const struct PatchSite *site = &code->sites[index];
        if (site->feature == PATCH_VERW && patchTarget(site) != (uintptr_t)&verwSelector) {
            return false;
        }
    }
    return true;
}

void patchKernelCode(const struct BootInfo *info, uint32_t features) {
    const struct PatchCode code = {
        .sites = patchSitesStart,
        .count = (size_t)(patchSitesEnd - patchSitesStart),
        .start = (uintptr_t)kernelCodeStart,
        .end = (uintptr_t)kernelCodeEnd,
        .toWritable = (ptrdiff_t)((uintptr_t)directMapAddress(info->kernelPhysicalBase) - info->kernelVirtualBase),
        .features = features,
    };
    patchedFeatures = features;
    patchedPlaces = patchApply(&code);
    // Serializing: written through another address, the old instructions may already be fetched.
    cpuid(0, 0);
    if (patchedPlaces < 0 || !patchHolds(&code) || !verwReachesItsWord(&code)) {
        panic("the kernel's code not patched for this CPU (error %d)", patchedPlaces);
    }
}

void patchReport(void) {
    char names[128] = "";
    size_t length = 0;
    for (unsigned feature = 0; feature < PATCH_FEATURES; feature++) {
        if ((patchedFeatures >> feature & 1) != 0) {
            length += formatText(names + length, sizeof(names) - length, "%s%s", length == 0 ? ": " : ", ",
                                 FEATURE_NAMES[feature]);
        }
    }
    logInfo("%d of %zu places in the code%s", patchedPlaces, (size_t)(patchSitesEnd - patchSitesStart), names);
}
