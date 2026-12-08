// The kernel's returns, which some CPUs guess from what a program trained. Clang makes each a jump to one return
// (arch/thunks.S); the boot rewrites it to a plain return where the CPU allows, or to a jump to the safe return, as
// Linux's apply_returns. The build lists them (tools/thunk_places.py), and fails if one is missing: with safe RET it
// would be open.
#pragma once

#include "arch/thunk_places.h"

struct ReturnCode {
    struct ThunkPlaces places;
    // Against ITS: a return that would be in a cache line's first half keeps its jump.
    bool avoidFirstHalf;
    // Against SRSO: where every return jumps instead, the safe return's thunk as mapped (arch/safe_return.h); 0 where
    // not needed.
    uintptr_t safeReturn;
};

// Writes the returns: how many keep their jump against ITS, or -EINVAL, nothing written, for a list or thunk that is
// not as it should be. One core running, the safe return mapped; the caller serializes it.
int returnsApply(const struct ReturnCode *code);

// Whether each place holds what returnsApply leaves.
bool returnsHold(const struct ReturnCode *code);

// Clang's name for the return all others jump to. Never called from C.
extern const char __x86_return_thunk[];
