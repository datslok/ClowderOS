// Code patched at boot (arch/patch.h): wanted instructions written over their NOPs, the rest left, bad rows refused
// before anything is written.
#include "arch/patch.h"
#include "lib/errno.h"
#include "lib/memory.h"
#include "test.h"

static constexpr size_t CODE_SIZE = 64;
static constexpr uint8_t FILLER = 0xcc;

// The code as it runs, and its writable view: another copy here, where the kernel has one memory at two addresses, so
// a write to the wrong one shows. Static, within an offset's reach of the rows.
static uint8_t code[CODE_SIZE + PATCH_LENGTH_MAX];
static uint8_t view[CODE_SIZE + PATCH_LENGTH_MAX];
static const uint8_t CLAC[] = {0x0f, 0x01, 0xca};
static const uint8_t LFENCE[] = {0x0f, 0xae, 0xe8};
static const uint8_t LONG[] = {1, 2, 3, 4, 5, 6, 7, 8};
static const uint8_t NOP3[] = {0x0f, 0x1f, 0x00};
static const uint8_t NOP8[] = {0x0f, 0x1f, 0x84, 0, 0, 0, 0, 0};
static struct PatchSite sites[3];

static void point(struct PatchSite *site, size_t place, const uint8_t *bytes, uint8_t length, uint8_t feature) {
    site->place = (int32_t)((intptr_t)&code[place] - (intptr_t)&site->place);
    site->code = (int32_t)((intptr_t)bytes - (intptr_t)&site->code);
    site->length = length;
    site->feature = feature;
}

// A 3-byte place at 5, another at 30, an 8-byte one ending the code.
static struct PatchCode setUp(uint32_t features) {
    memset(code, FILLER, sizeof(code));
    memcpy(&code[5], NOP3, sizeof(NOP3));
    memcpy(&code[30], NOP3, sizeof(NOP3));
    memcpy(&code[CODE_SIZE - 8], NOP8, sizeof(NOP8));
    memcpy(view, code, sizeof(code));
    point(&sites[0], 5, CLAC, sizeof(CLAC), PATCH_SMAP);
    point(&sites[1], 30, LFENCE, sizeof(LFENCE), PATCH_FENCE_SWAPGS_KERNEL);
    point(&sites[2], CODE_SIZE - 8, LONG, sizeof(LONG), PATCH_SMAP);
    return (struct PatchCode){
        .sites = sites,
        .count = 3,
        .start = (uintptr_t)code,
        .end = (uintptr_t)code + CODE_SIZE,
        .toWritable = (ptrdiff_t)((uintptr_t)view - (uintptr_t)code),
        .features = features,
    };
}

TEST(wantedInstructionsAreWrittenThroughTheWritableViewAndNothingElse) {
    struct PatchCode patch = setUp(1u << PATCH_SMAP);
    uint8_t expected[sizeof(code)];
    uint8_t before[sizeof(code)];
    memcpy(expected, code, sizeof(code));
    memcpy(before, code, sizeof(code));
    memcpy(&expected[5], CLAC, sizeof(CLAC));
    memcpy(&expected[CODE_SIZE - 8], LONG, sizeof(LONG));
    CHECK_EQUAL(patchApply(&patch), 2);
    CHECK_EQUAL(memcmp(view, expected, sizeof(view)), 0);
    CHECK_EQUAL(memcmp(code, before, sizeof(code)), 0);
}

TEST(noFeatureWantedWritesNothing) {
    struct PatchCode patch = setUp(0);
    CHECK_EQUAL(patchApply(&patch), 0);
    CHECK_EQUAL(memcmp(view, code, sizeof(view)), 0);
    CHECK(patchHolds(&patch));
}

// The code seen once the writes have reached it: each place right, then one wanted left a NOP, then one not wanted
// written.
TEST(theCheckSeesAPlaceHoldingTheWrongBytes) {
    struct PatchCode patch = setUp(1u << PATCH_FENCE_SWAPGS_KERNEL);
    CHECK(!patchHolds(&patch));
    CHECK_EQUAL(patchApply(&patch), 1);
    memcpy(code, view, sizeof(code));
    CHECK(patchHolds(&patch));
    memcpy(&code[CODE_SIZE - 8], LONG, sizeof(LONG));
    CHECK(!patchHolds(&patch));
}

static void checkRefused(const struct PatchCode *patch) {
    uint8_t before[sizeof(view)];
    memcpy(before, view, sizeof(view));
    CHECK_EQUAL(patchApply(patch), -EINVAL);
    CHECK_EQUAL(memcmp(view, before, sizeof(view)), 0);
}

// The last row is the bad one, so a patcher checking as it writes would have written the first.
TEST(aBadRowIsRefusedBeforeAnythingIsWritten) {
    const uint32_t all = (1u << PATCH_FEATURES) - 1;
    struct PatchCode patch = setUp(all);
    sites[2].feature = PATCH_FEATURES;
    checkRefused(&patch);
    patch = setUp(all);
    sites[2].length = 0;
    checkRefused(&patch);
    patch = setUp(all);
    sites[2].length = PATCH_LENGTH_MAX + 1;
    checkRefused(&patch);
    // Its last byte past the code's end; then before its start.
    patch = setUp(all);
    patch.end--;
    checkRefused(&patch);
    patch = setUp(all);
    patch.start += 6;
    checkRefused(&patch);
    // Not its NOP: the table and the code disagree.
    patch = setUp(all);
    code[CODE_SIZE - 1] = 1;
    checkRefused(&patch);
}
