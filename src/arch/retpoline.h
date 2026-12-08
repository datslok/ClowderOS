// The kernel's calls and jumps by pointer, whose target a CPU guesses and a program can train (Spectre v2). Clang sends
// each to a thunk making it as a return, the retpoline (arch/thunks.S); the boot rewrites them all for a CPU better off
// with another form, as Linux's apply_retpolines. The build lists them (tools/thunk_places.py); one missing from the
// list would be slower, never open.
#pragma once

#include "arch/thunk_places.h"

enum IndirectForm : uint8_t { INDIRECT_PLAIN, INDIRECT_LFENCE, INDIRECT_RETPOLINE };

struct RetpolineCode {
    struct ThunkPlaces places;
    enum IndirectForm form;
    // Against ITS: a plain branch that would end in a cache line's first half goes by a jump in a second half, each its
    // own, as the CPU guesses by the jump's address. The other forms do not need it.
    bool avoidFirstHalf;
    // Those jumps, made by the build: cache lines, eight in each one's second half.
    uintptr_t itsJumps;
    size_t itsLines;
};

// Writes every place in the form: how many go by a jump elsewhere, or -EINVAL, nothing written, for a bad list or too
// few of those jumps. One core running; the caller serializes it.
int retpolineApply(const struct RetpolineCode *code);

// Whether each place holds what retpolineApply leaves.
bool retpolineHolds(const struct RetpolineCode *code);

// Clang's name for the thunk of r11, the only register it uses. Never called from C.
extern const char __x86_indirect_thunk_r11[];
