// The kernel's calls and jumps by pointer, whose target a CPU guesses and a program can train (Spectre v2). Clang sends
// each to a thunk making it as a return, the retpoline (arch/retpoline_thunk.S); the boot rewrites them all for a CPU
// better off with another form, as Linux's apply_retpolines. The build lists them (tools/retpoline_places.py); one
// missing from the list would be slower, never open.
#pragma once

#include <stddef.h>
#include <stdint.h>

enum IndirectForm : uint8_t { INDIRECT_PLAIN, INDIRECT_LFENCE, INDIRECT_RETPOLINE };

// CS-prefixed (-mindirect-branch-cs-prefix), so an LFENCE and the branch fit in the same bytes.
static constexpr size_t RETPOLINE_LENGTH = 6;

struct RetpolineCode {
    // 32-bit offsets from their own fields, as the exception table's (lib/extable.h).
    const int32_t *places;
    size_t count;
    // The code's bounds, and the distance to its writable view, as struct PatchCode's (arch/patch.h).
    uintptr_t start;
    uintptr_t end;
    ptrdiff_t toWritable;
    uintptr_t thunk;
    enum IndirectForm form;
};

// Writes every place in the form: 0, or -EINVAL, nothing written, for an empty list or a place outside the code or not
// a call or jump to the thunk. One core running; the caller serializes it.
int retpolineApply(const struct RetpolineCode *code);

// Whether each place holds a call or a jump in the form.
bool retpolineHolds(const struct RetpolineCode *code);

// Clang's name for the thunk of r11, the only register it uses. Never called from C.
extern const char __x86_indirect_thunk_r11[];
