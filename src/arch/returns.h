// The kernel's returns, which some CPUs guess from what a program trained. Clang makes each a jump to one return
// (arch/thunks.S); the boot rewrites it to a plain return where the CPU allows, or to a jump to the safe return, as
// Linux's apply_returns. The build lists them (tools/thunk_places.py), and fails if one is missing: with safe RET it
// would be open.
#pragma once

#include "arch/thunk_places.h"

// Plain; Zen 1 and 2's against Retbleed, one return for all, and against SRSO too (arch/zen2_return.h); Zen 3 and 4's
// safe return (arch/safe_return.h).
enum ReturnForm : uint8_t { RETURN_PLAIN, RETURN_UNTRAINED, RETURN_SAFE_ZEN2, RETURN_SAFE_ZEN4 };

struct ReturnCode {
    struct ThunkPlaces places;
    // Against ITS: a return that would be in a cache line's first half keeps its jump.
    bool avoidFirstHalf;
    // Against SRSO and Retbleed: where every return jumps instead, in every form but the plain one; 0 for that.
    uintptr_t safeReturn;
};

// Writes the returns: how many keep their jump against ITS, or -EINVAL, nothing written, for a list or thunk that is
// not as it should be. One core running, the safe return mapped; the caller serializes it.
int returnsApply(const struct ReturnCode *code);

// Whether each place holds what returnsApply leaves.
bool returnsHold(const struct ReturnCode *code);

// Clang's name for the return all others jump to. Never called from C.
extern const char __x86_return_thunk[];
