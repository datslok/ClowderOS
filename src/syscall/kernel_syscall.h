// The kernel's side of the syscall entry (arch/syscall.h): the dispatch the entry calls, the work before any return
// to user mode, and user threads started (docs/research/USER_MODE.md).
#pragma once

#include "arch/idt.h"
#include "mm/address_space.h"
#include "sched/thread.h"

#include <stdint.h>

// Linux's exit_to_user_mode_loop, interrupts off: while a reschedule is wanted, interrupts on and the scheduler run,
// then off and the flags read again; signals join it later. Returns with interrupts off, nothing left to do.
void syscallExitToUser(struct InterruptFrame *frame);

// A thread bound to core that starts in user mode in space at rip, its stack at rsp: Linux's start_thread, its frame
// at the top of its stack, every register zero. Not queued yet (threadWakeNew); nullptr when memory runs out.
struct Thread *userThreadCreateOn(unsigned core, struct AddressSpace *space, uint64_t rip, uint64_t rsp,
                                  const char *name);
