// Linux's system calls by number (docs/research/USER_MODE.md): a table of handlers indexed by Linux's x86-64
// numbers (syscall/numbers.h), each registered by one line in syscall/table.c. Pure: the dispatch reads the table and
// the frame only, so the Windows tests run it; syscall/kernel_syscall.c is the kernel's entry around it.
#pragma once

#include "arch/idt.h"
#include "syscall/numbers.h"

#include <stdint.h>

// A call's handler: its arguments in the frame's rdi, rsi, rdx, r10, r8, r9 (syscallArgument), as Linux's
// __x64_sys_* read pt_regs; its result a value or a negative Linux error code, for rax.
typedef int64_t SyscallHandler(struct InterruptFrame *frame);

// The calls this kernel answers; nullptr where it does not (yet).
extern SyscallHandler *const syscallHandlers[SYSCALL_COUNT];

// Argument index (0-5) of a call, Linux's x86-64 order: R10 stands in for RCX, which syscall overwrites.
static inline uint64_t syscallArgument(const struct InterruptFrame *frame, unsigned index) {
    const uint64_t arguments[] = {frame->rdi, frame->rsi, frame->rdx, frame->r10, frame->r8, frame->r9};
    return arguments[index];
}

// Linux's do_syscall_x64 and its caller's fallback: number's handler run, its result in the frame's rax, true. Else
// false: a number past the table, or one with no handler (Linux's sys_ni_syscall), answers -ENOSYS, except -1,
// which leaves rax as the entry set it (Linux's "historical bogosity", kept for tracers). The number is read as
// unsigned and clamped so a mispredicted check reads no slot past the table.
bool syscallRun(SyscallHandler *const handlers[SYSCALL_COUNT], struct InterruptFrame *frame, int64_t number);

// Linux's name for number, or nullptr where it has none.
const char *syscallName(int64_t number);
