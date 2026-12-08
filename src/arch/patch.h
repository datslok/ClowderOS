// Code patched once at boot to fit the CPU, Linux's alternatives (arch/x86/kernel/alternative.c): each place holds a
// NOP as long as the instruction some CPUs want there (arch/asm.h's PATCH_IN), and the boot writes the wanted ones over
// theirs, so no path tests a flag. NOPs first, as CLAC and STAC fault on a CPU without SMAP and an exception may come
// before the patching. Read by the assembler too, so its C parts are hidden from it.
#pragma once

// What an instruction is wanted for; a set of them is a bit each.
#define PATCH_SMAP 0
#define PATCH_FENCE_SWAPGS_USER 1
#define PATCH_FENCE_SWAPGS_KERNEL 2
#define PATCH_VERW 3
#define PATCH_BRANCH_HISTORY 4
#define PATCH_SKIP_RETURN_FILL 5
#define PATCH_IBRS 6
#define PATCH_IBPB 7
#define PATCH_SAFE_RETURN 8
#define PATCH_SAFE_RETURN_ZEN2 9
#define PATCH_UNTRAIN 10
#define PATCH_FEATURES 11

#ifndef __ASSEMBLER__

#include <stddef.h>
#include <stdint.h>

// One store's worth: an NMI or #MC while patching runs this very code and must find the old instruction or the new one,
// and an interrupt never splits a store of its own core. Linux stops NMIs instead.
static constexpr size_t PATCH_LENGTH_MAX = 8;

// PATCH_IN's row: 32-bit offsets from their own fields, as the exception table's (lib/extable.h). displacement: where
// in the instruction its 32-bit distance from RIP starts, 0 without one; assembled for where the copy lies, it is
// corrected for the place. Linux decodes the instruction to find it. target: what it must then reach, 0 where that is
// not checked; with one, the distance must end the instruction. inSafeReturn: 1 if it reaches the safe return's page
// (arch/safe_return.h), which runs elsewhere than in the image. A place may have several rows, of one length
// (PATCH_OR), at most one wanted.
struct PatchSite {
    int32_t place;
    int32_t code;
    int32_t target;
    uint8_t length;
    uint8_t feature;
    uint8_t displacement;
    uint8_t inSafeReturn;
};

struct PatchCode {
    const struct PatchSite *sites;
    size_t count;
    // The code's bounds, no place outside them.
    uintptr_t start;
    uintptr_t end;
    // Added to a place's address for one that can be written: the direct map's. The 8 bytes from each place must be
    // there, the last one's too, which are written back as they were past the instruction.
    ptrdiff_t toWritable;
    // From the safe return's page in the image to where it is mapped to run; for PATCH_SAFE_RETURN alone.
    ptrdiff_t safeReturnMoved;
    uint32_t features;
};

// Writes each wanted instruction: the places written, or -EINVAL, nothing written, for a row of no known feature, a
// length of 0 or past 8, a displacement past the instruction's end, a place outside the code or not holding its NOP.
// One core running; the caller serializes it.
int patchApply(const struct PatchCode *code);

// A place's first bytes written through its writable view, at most PATCH_LENGTH_MAX, in one store.
void patchWrite(uintptr_t place, ptrdiff_t toWritable, const void *bytes, size_t length);

// Whether each place holds what patchApply leaves: its wanted row's instruction, reaching its target, else its NOP.
// False too if two rows want one place.
bool patchHolds(const struct PatchCode *code);

#endif
