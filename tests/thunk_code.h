// Code holding branches to a thunk, for the tests that rewrite them (retpoline_test.c, returns_test.c). Aligned to a
// cache line, as ITS depends on where in one a branch ends.
#pragma once

#include "arch/thunk_places.h"
#include "lib/memory.h"
#include "test.h"

static constexpr size_t CODE_SIZE = 512;
// In a cache line's second half.
static constexpr size_t THUNK = 480;
static constexpr uint8_t FILLER = 0x90;
static constexpr size_t PLACES_MAX = 24;

// The code as it runs, and its writable view: another copy here, as in tests/patch_test.c.
alignas(64) static uint8_t code[CODE_SIZE];
static uint8_t view[CODE_SIZE];
static int32_t rows[PLACES_MAX];

static inline void branchFrom(uint8_t *bytes, size_t place, uint8_t opcode, size_t target) {
    int32_t distance = (int32_t)target - (int32_t)(place + THUNK_BRANCH_LENGTH);
    bytes[place] = 0x2e;
    bytes[place + 1] = opcode;
    memcpy(&bytes[place + 2], &distance, sizeof(distance));
}

static inline struct ThunkPlaces emptyCode(void) {
    memset(code, FILLER, sizeof(code));
    memcpy(view, code, sizeof(code));
    return (struct ThunkPlaces){
        .rows = rows,
        .start = (uintptr_t)code,
        .end = (uintptr_t)code + CODE_SIZE,
        .toWritable = (ptrdiff_t)((uintptr_t)view - (uintptr_t)code),
        .thunk = (uintptr_t)&code[THUNK],
    };
}

static inline void addBranch(struct ThunkPlaces *places, size_t place, uint8_t opcode) {
    branchFrom(code, place, opcode, THUNK);
    memcpy(view, code, sizeof(code));
    rows[places->count] = (int32_t)((intptr_t)&code[place] - (intptr_t)&rows[places->count]);
    places->count++;
}

// The view as expected and the code untouched; then the code as the view, as at boot, for the check after.
static inline void checkViewThenRun(const uint8_t *expected, const uint8_t *before) {
    CHECK_EQUAL(memcmp(view, expected, sizeof(view)), 0);
    CHECK_EQUAL(memcmp(code, before, sizeof(code)), 0);
    memcpy(code, view, sizeof(code));
}
