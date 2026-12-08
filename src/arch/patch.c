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

static constexpr size_t DISPLACEMENT_SIZE = sizeof(uint32_t);

static uintptr_t targetMoved(const struct PatchCode *code, const struct PatchSite *site) {
    return site->inSafeReturn != 0 ? (uintptr_t)code->safeReturnMoved : 0;
}

// The instruction as it must be at its place, in bytes of at least its length: the distance from RIP grows by what the
// instruction and its target moved, wrapping in 32 bits as the CPU's sum does within the kernel's 2 GiB.
static void instructionFor(const struct PatchCode *code, const struct PatchSite *site, void *bytes) {
    uintptr_t copy = (uintptr_t)&site->code + (uintptr_t)(intptr_t)site->code;
    memcpy(bytes, (const void *)copy, site->length);
    if (site->displacement != 0) {
        uint32_t distance;
        memcpy(&distance, (const char *)bytes + site->displacement, sizeof(distance));
        distance += (uint32_t)(copy - placeOf(site) + targetMoved(code, site));
        memcpy((char *)bytes + site->displacement, &distance, sizeof(distance));
    }
}

static bool wanted(const struct PatchCode *code, const struct PatchSite *site) {
    return (code->features >> site->feature & 1) != 0;
}

static bool siteIsValid(const struct PatchCode *code, const struct PatchSite *site) {
    uintptr_t place = placeOf(site);
    return site->feature < PATCH_FEATURES && site->length != 0 && site->length <= PATCH_LENGTH_MAX &&
           (site->displacement == 0 || site->displacement + DISPLACEMENT_SIZE <= site->length) &&
           place >= code->start && place < code->end && site->length <= code->end - place &&
           memcmp((const void *)place, NOPS[site->length], site->length) == 0;
}

void patchWrite(uintptr_t place, ptrdiff_t toWritable, const void *bytes, size_t length) {
    volatile UnalignedWord *target = (volatile UnalignedWord *)(place + (uintptr_t)toWritable);
    uint64_t word = *target;
    memcpy(&word, bytes, length);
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
            uint8_t instruction[PATCH_LENGTH_MAX];
            instructionFor(code, &code->sites[index], instruction);
            patchWrite(placeOf(&code->sites[index]), code->toWritable, instruction, code->sites[index].length);
            written++;
        }
    }
    return written;
}

// Read as the CPU would, apart from instructionFor, so a distance corrected wrong shows.
static bool reachesTarget(const struct PatchCode *code, const struct PatchSite *site) {
    int32_t distance;
    memcpy(&distance, (const char *)placeOf(site) + site->displacement, sizeof(distance));
    return placeOf(site) + site->length + (uintptr_t)(intptr_t)distance ==
           (uintptr_t)&site->target + (uintptr_t)(intptr_t)site->target + targetMoved(code, site);
}

// The rows wanting a place. Every row read: there are under 200, once a boot.
static size_t wantedAt(const struct PatchCode *code, uintptr_t place) {
    size_t count = 0;
    for (size_t index = 0; index < code->count; index++) {
        count += placeOf(&code->sites[index]) == place && wanted(code, &code->sites[index]) ? 1 : 0;
    }
    return count;
}

static bool siteHolds(const struct PatchCode *code, const struct PatchSite *site) {
    const void *place = (const void *)placeOf(site);
    size_t wantedRows = wantedAt(code, placeOf(site));
    if (wantedRows == 0) {
        return memcmp(place, NOPS[site->length], site->length) == 0;
    }
    if (!wanted(code, site)) {
        return true;
    }
    uint8_t instruction[PATCH_LENGTH_MAX];
    instructionFor(code, site, instruction);
    return wantedRows == 1 && memcmp(place, instruction, site->length) == 0 &&
           (site->target == 0 || reachesTarget(code, site));
}

bool patchHolds(const struct PatchCode *code) {
    for (size_t index = 0; index < code->count; index++) {
        if (!siteHolds(code, &code->sites[index])) {
            return false;
        }
    }
    return true;
}
