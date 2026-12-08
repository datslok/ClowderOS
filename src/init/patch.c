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
    [PATCH_BRANCH_HISTORY] = "branch history cleared",
    [PATCH_SKIP_RETURN_FILL] = "return fill skipped",
    [PATCH_IBRS] = "IBRS at entry and exit",
};

static const char *const FORM_NAMES[] = {
    [INDIRECT_RETPOLINE] = "retpolines",
    [INDIRECT_LFENCE] = "behind an LFENCE",
    [INDIRECT_PLAIN] = "plain",
};

static enum IndirectForm indirectForm;
static uint32_t patchedFeatures;
static int patchedPlaces;

void patchKernelCode(const struct BootInfo *info, uint32_t features, enum IndirectForm form) {
    const struct PatchCode code = {
        .sites = patchSitesStart,
        .count = (size_t)(patchSitesEnd - patchSitesStart),
        .start = (uintptr_t)kernelCodeStart,
        .end = (uintptr_t)kernelCodeEnd,
        .toWritable = (ptrdiff_t)((uintptr_t)directMapAddress(info->kernelPhysicalBase) - info->kernelVirtualBase),
        .features = features,
    };
    const struct RetpolineCode retpolines = {
        .places = retpolinePlacesStart,
        .count = (size_t)(retpolinePlacesEnd - retpolinePlacesStart),
        .start = code.start,
        .end = code.end,
        .toWritable = code.toWritable,
        .thunk = (uintptr_t)__x86_indirect_thunk_r11,
        .form = form,
    };
    indirectForm = form;
    patchedFeatures = features;
    patchedPlaces = patchApply(&code);
    int rewritten = retpolineApply(&retpolines);
    // Serializing: written through another address, the old instructions may already be fetched.
    cpuid(0, 0);
    if (patchedPlaces < 0 || !patchHolds(&code)) {
        panic("the kernel's code not patched for this CPU (error %d)", patchedPlaces);
    }
    if (rewritten < 0 || !retpolineHolds(&retpolines)) {
        panic("the kernel's calls by pointer not patched for this CPU (error %d)", rewritten);
    }
}

void patchReport(void) {
    char names[192] = "";
    size_t length = 0;
    for (unsigned feature = 0; feature < PATCH_FEATURES; feature++) {
        if ((patchedFeatures >> feature & 1) != 0) {
            length += formatText(names + length, sizeof(names) - length, "%s%s", length == 0 ? ": " : ", ",
                                 FEATURE_NAMES[feature]);
        }
    }
    logInfo("%d of %zu places in the code%s", patchedPlaces, (size_t)(patchSitesEnd - patchSitesStart), names);
    logInfo("%zu calls and jumps by pointer: %s", (size_t)(retpolinePlacesEnd - retpolinePlacesStart),
            FORM_NAMES[indirectForm]);
}
