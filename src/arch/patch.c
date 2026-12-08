#include "arch/patch.h"

#include "lib/errno.h"
#include "lib/memory.h"

// The SDM's recommended NOP of each length (its NOP instruction's table), one instruction each; .nops emits the same.
static const uint8_t NOPS[PATCH_LENGTH_MAX + 1][PATCH_LENGTH_MAX] = {
    {},
    {0x90},
    {0x66, 0x90},
    {0x0f, 0x1f, 0x00},
    {0x0f, 0x1f, 0x40, 0x00},
    {0x0f, 0x1f, 0x44, 0x00, 0x00},
    {0x66, 0x0f, 0x1f, 0x44, 0x00, 0x00},
    {0x0f, 0x1f, 0x80, 0x00, 0x00, 0x00, 0x00},
    {0x0f, 0x1f, 0x84, 0x00, 0x00, 0x00, 0x00, 0x00},
};

typedef uint64_t UnalignedWord [[gnu::aligned(1), gnu::may_alias]];

static uintptr_t placeOf(const struct PatchSite *site) {
    return (uintptr_t)&site->place + (uintptr_t)(intptr_t)site->place;
}

static const void *codeOf(const struct PatchSite *site) {
    return (const char *)&site->code + site->code;
}

static bool wanted(const struct PatchCode *code, const struct PatchSite *site) {
    return (code->features >> site->feature & 1) != 0;
}

static bool siteIsValid(const struct PatchCode *code, const struct PatchSite *site) {
    uintptr_t place = placeOf(site);
    return site->feature < PATCH_FEATURES && site->length != 0 && site->length <= PATCH_LENGTH_MAX &&
           place >= code->start && place < code->end && site->length <= code->end - place &&
           memcmp((const void *)place, NOPS[site->length], site->length) == 0;
}

static void writeSite(const struct PatchCode *code, const struct PatchSite *site) {
    volatile UnalignedWord *target = (volatile UnalignedWord *)(placeOf(site) + (uintptr_t)code->toWritable);
    uint64_t word = *target;
    memcpy(&word, codeOf(site), site->length);
    *target = word;
}

int patchApply(const struct PatchCode *code) {
    for (size_t index = 0; index < code->count; index++) {
        if (!siteIsValid(code, &code->sites[index])) {
            return -EINVAL;
        }
    }
    int written = 0;
    for (size_t index = 0; index < code->count; index++) {
        if (wanted(code, &code->sites[index])) {
            writeSite(code, &code->sites[index]);
            written++;
        }
    }
    return written;
}

bool patchHolds(const struct PatchCode *code) {
    for (size_t index = 0; index < code->count; index++) {
        const struct PatchSite *site = &code->sites[index];
        const void *expected = wanted(code, site) ? codeOf(site) : NOPS[site->length];
        if (memcmp((const void *)placeOf(site), expected, site->length) != 0) {
            return false;
        }
    }
    return true;
}
