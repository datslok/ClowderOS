// The switch from one thread's kernel stack to another's, as Linux's __switch_to_asm (docs/research/SCHEDULER.md):
// the six registers the C ABI says a callee keeps are pushed on the old stack, the stack pointer swapped, the new
// thread's six popped. The others need no saving: the switch is a call, so its caller already counts them lost.
// Declared sysv_abi, which the kernel uses anyway, so the Windows tests can run the same assembly.
#pragma once

#include <stdint.h>

// What a stopped thread's stack holds at its saved pointer, lowest first: archSwitchStacks's pushes, then where it
// returns. Linux's inactive_task_frame; switch_stacks.S depends on this order.
struct SwitchFrame {
    uint64_t r15;
    uint64_t r14;
    uint64_t r13;
    uint64_t r12;
    uint64_t rbx;
    uint64_t rbp;
    uint64_t returnAddress;
};

// Where a new thread begins, on its own stack: from is what the switch into it passed, argument its frame's. It must
// never return: below it is nothing to return to.
typedef __attribute__((sysv_abi)) void SwitchStart(void *from, void *argument);

// Saves this thread's registers on its stack and its stack pointer in *save, then resumes the thread whose saved
// pointer is stack. Returns, once some thread switches back to this one, the from that thread passed.
[[gnu::sysv_abi]] void *archSwitchStacks(uintptr_t *save, uintptr_t stack, void *from);

// A new thread's first frame, built below top (16-byte aligned): the switch into it returns into archThreadStart,
// which calls start(from, argument) on an aligned stack. Returns the stack pointer to pass to archSwitchStacks.
uintptr_t archSwitchFrameInit(uintptr_t top, SwitchStart *start, void *argument);

// The new thread's first code (switch_stacks.S): start comes in rbx and argument in r12, as Linux's ret_from_fork_asm.
extern const char archThreadStart[];
