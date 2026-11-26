// x86-64's chain of stack frames, for the panic's call stack (docs/research/LOGGING.md). With frame pointers kept
// (-fno-omit-frame-pointer -mno-omit-leaf-frame-pointer, the Makefile), each frame holds the caller's frame pointer
// and then the return address into the caller, as FreeBSD, Haiku and Managarm walk them.
#pragma once

#include <stddef.h>
#include <stdint.h>

// Where frames may be and where the kernel's code is: a frame is read only when both its words lie in [low, high).
struct FrameBounds {
    uintptr_t low;
    uintptr_t high;
    uintptr_t codeStart;
    uintptr_t codeEnd;
};

// Follows the chain from framePointer, writing up to most return addresses, nearest first; returns how many. Stops
// at a frame misaligned or outside the bounds, a return address outside the code, a caller's frame not above its
// callee's (a loop), or most: a broken stack ends the walk instead of faulting.
size_t framesWalk(uintptr_t framePointer, const struct FrameBounds *bounds, uintptr_t *returnAddresses, size_t most);
