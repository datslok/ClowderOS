// The places where the compiler branches to a thunk instead of calling by pointer (arch/retpoline.h) or returning
// (arch/returns.h), listed by the build (tools/thunk_places.py), so the boot can rewrite them for the CPU. Each is a
// CS-prefixed call or jump.
#pragma once

#include <stddef.h>
#include <stdint.h>

static constexpr size_t THUNK_BRANCH_LENGTH = 6;
static constexpr uint8_t CS_PREFIX = 0x2e;
static constexpr uint8_t CALL_OPCODE = 0xe8;
static constexpr uint8_t JUMP_OPCODE = 0xe9;

struct ThunkPlaces {
    // 32-bit offsets from their own fields, as the exception table's (lib/extable.h).
    const int32_t *rows;
    size_t count;
    // The code's bounds, and the distance to its writable view, as struct PatchCode's (arch/patch.h).
    uintptr_t start;
    uintptr_t end;
    ptrdiff_t toWritable;
    uintptr_t thunk;
};

uintptr_t thunkPlaceAt(const struct ThunkPlaces *places, size_t index);

// Whether the place holds a CS-prefixed call or jump to the target.
bool thunkPlaceReaches(uintptr_t place, uintptr_t target);

// Whether there are places, all inside the code and branching to the thunk.
bool thunkPlacesAreValid(const struct ThunkPlaces *places);

// Whether a branch at the place can reach the target: 2 GiB either way.
bool thunkPlaceCanReach(uintptr_t place, uintptr_t target);

// Writes the place's branch, a call or a jump as it was, to reach the target.
void thunkPlaceRedirect(const struct ThunkPlaces *places, uintptr_t place, uintptr_t target);

// Indirect Target Selection, a flaw of some Intel CPUs: a return or a branch by pointer whose last byte is in the first
// half of a 64-byte cache line may be guessed from another branch's target. Sliding the kernel (KASLR) moves whole
// pages, so never changes the half.
static inline bool itsReaches(uintptr_t lastByte) {
    return lastByte % 64 < 32;
}
