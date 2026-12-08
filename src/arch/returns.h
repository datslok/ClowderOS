// The kernel's returns, which some CPUs guess from what a program trained. Clang makes each a jump to one return
// (arch/thunks.S); the boot rewrites it to a plain return where the CPU allows, as Linux's apply_returns. The build
// lists them (tools/thunk_places.py); one missing from the list keeps its jump: slower, but out of ITS's reach.
#pragma once

#include "arch/thunk_places.h"

struct ReturnCode {
    struct ThunkPlaces places;
    // Against ITS: a return that would be in a cache line's first half keeps its jump.
    bool avoidFirstHalf;
};

// Writes the plain returns: how many keep their jump, or -EINVAL, nothing written, for a list or thunk that is not as
// it should be. One core running; the caller serializes it.
int returnsApply(const struct ReturnCode *code);

// Whether each place holds what returnsApply leaves.
bool returnsHold(const struct ReturnCode *code);

// Clang's name for the return all others jump to. Never called from C.
extern const char __x86_return_thunk[];
