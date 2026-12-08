#include "init/patch.h"

#include "arch/cpu.h"
#include "arch/returns.h"
#include "arch/safe_return.h"
#include "arch/sections.h"
#include "arch/zen2_return.h"
#include "lib/format.h"
#include "lib/memory.h"
#include "lib/symbols.h"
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
    [PATCH_IBPB] = "IBPB at entry",
    [PATCH_SAFE_RETURN] = "returns untrained",
    [PATCH_SAFE_RETURN_ZEN2] = "returns untrained",
    [PATCH_UNTRAIN] = "returns untrained",
};

static const char *const FORM_NAMES[] = {
    [INDIRECT_RETPOLINE] = "retpolines",
    [INDIRECT_LFENCE] = "behind an LFENCE",
    [INDIRECT_PLAIN] = "plain",
};

static const struct {
    const char *name;
    uint32_t features;
} RETURN_FORMS[] = {
    [RETURN_PLAIN] = {.name = "plain"},
    [RETURN_UNTRAINED] = {.name = "untrained return thunk", .features = 1u << PATCH_UNTRAIN},
    [RETURN_SAFE_ZEN2] = {.name = "safe RET, Zen 1 and 2's", .features = 1u << PATCH_SAFE_RETURN_ZEN2},
    [RETURN_SAFE_ZEN4] = {.name = "safe RET, Zen 3 and 4's", .features = 1u << PATCH_SAFE_RETURN},
};

static enum IndirectForm indirectForm;
static enum ReturnForm returnForm;
static uint32_t patchedFeatures;
static int patchedPlaces;
static int movedBranches;
static int movedReturns;

static struct ThunkPlaces thunkPlaces(const struct PatchCode *code, const int32_t *start, const int32_t *end,
                                      const char *thunk) {
    return (struct ThunkPlaces){
        .rows = start,
        .count = (size_t)(end - start),
        .start = code->start,
        .end = code->end,
        .toWritable = code->toWritable,
        .thunk = (uintptr_t)thunk,
    };
}

// Where every return jumps, 0 for plain ones; moved: from the safe return's page in the image to its stretch.
static uintptr_t returnTarget(enum ReturnForm form, ptrdiff_t moved) {
    switch (form) {
    case RETURN_PLAIN:
        break;
    case RETURN_UNTRAINED:
        return (uintptr_t)retbleedReturn;
    case RETURN_SAFE_ZEN2:
        return (uintptr_t)zen2ReturnThunk;
    case RETURN_SAFE_ZEN4:
        return (uintptr_t)safeReturnThunk + SAFE_RETURN_SECOND_PAGE + (uintptr_t)moved;
    }
    return 0;
}

void patchKernelCode(const struct BootInfo *info, const struct KernelPatches *patches) {
    returnForm = patches->returnForm;
    const ptrdiff_t safeReturnMoved = (ptrdiff_t)(patches->safeReturn - (uintptr_t)safeReturnPage);
    const struct PatchCode code = {
        .sites = patchSitesStart,
        .count = (size_t)(patchSitesEnd - patchSitesStart),
        .start = (uintptr_t)kernelCodeStart,
        .end = (uintptr_t)kernelCodeEnd,
        .toWritable = (ptrdiff_t)((uintptr_t)directMapAddress(info->kernelPhysicalBase) - info->kernelVirtualBase),
        .safeReturnMoved = safeReturnMoved,
        .features = patches->features | RETURN_FORMS[returnForm].features,
    };
    const struct RetpolineCode retpolines = {
        .places = thunkPlaces(&code, retpolinePlacesStart, retpolinePlacesEnd, __x86_indirect_thunk_r11),
        .form = patches->form,
        .avoidFirstHalf = patches->avoidFirstHalf,
        .itsJumps = (uintptr_t)itsJumpsStart,
        .itsLines = (size_t)(itsJumpsEnd - itsJumpsStart) / 64,
    };
    const struct ReturnCode returns = {
        .places = thunkPlaces(&code, returnPlacesStart, returnPlacesEnd, __x86_return_thunk),
        .avoidFirstHalf = patches->avoidFirstHalf,
        .safeReturn = returnTarget(returnForm, safeReturnMoved),
    };
    indirectForm = patches->form;
    patchedFeatures = code.features;
    patchedPlaces = patchApply(&code);
    movedBranches = retpolineApply(&retpolines);
    movedReturns = returnsApply(&returns);
    // Serializing: written through another address, the old instructions may already be fetched.
    cpuid(0, 0);
    if (patchedPlaces < 0 || !patchHolds(&code)) {
        panic("the kernel's code not patched for this CPU (error %d)", patchedPlaces);
    }
    if (movedBranches < 0 || !retpolineHolds(&retpolines)) {
        panic("the kernel's calls by pointer not patched for this CPU (error %d)", movedBranches);
    }
    if (movedReturns < 0 || !returnsHold(&returns)) {
        panic("the kernel's returns not patched for this CPU (error %d)", movedReturns);
    }
}

static void reportPlaces(const int32_t *start, const int32_t *end, const char *what, const char *form, int moved) {
    char movedText[48] = "";
    if (moved != 0) {
        formatText(movedText, sizeof(movedText), ", %d moved out of ITS's reach", moved);
    }
    logInfo("%zu %s: %s%s", (size_t)(end - start), what, form, movedText);
}

// The form's name, and what the first return jumps to, read from the code, so the log shows more than the choice.
static void describeReturns(char *text, size_t size, const struct SymbolTable *symbols) {
    size_t length = formatText(text, size, "%s", RETURN_FORMS[returnForm].name);
    if (returnForm == RETURN_PLAIN) {
        return;
    }
    uintptr_t place = (uintptr_t)returnPlacesStart + (uintptr_t)(intptr_t)*returnPlacesStart;
    int32_t distance;
    memcpy(&distance, (const char *)place + THUNK_BRANCH_LENGTH - sizeof(distance), sizeof(distance));
    uintptr_t target = place + THUNK_BRANCH_LENGTH + (uintptr_t)(intptr_t)distance;
    length += formatText(text + length, size - length, ", by ");
    symbolsDescribe(text + length, size - length, symbols, target);
}

void patchReport(const struct SymbolTable *symbols) {
    char names[192] = "";
    size_t length = 0;
    for (unsigned feature = 0; feature < PATCH_FEATURES; feature++) {
        if ((patchedFeatures >> feature & 1) != 0) {
            length += formatText(names + length, sizeof(names) - length, "%s%s", length == 0 ? ": " : ", ",
                                 FEATURE_NAMES[feature]);
        }
    }
    logInfo("%d places in the code%s", patchedPlaces, names);
    reportPlaces(retpolinePlacesStart, retpolinePlacesEnd, "calls and jumps by pointer", FORM_NAMES[indirectForm],
                 movedBranches);
    char returns[SYMBOL_TEXT_MAX + 48];
    describeReturns(returns, sizeof(returns), symbols);
    reportPlaces(returnPlacesStart, returnPlacesEnd, "returns", returns, movedReturns);
}
