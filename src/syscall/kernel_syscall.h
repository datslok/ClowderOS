// The kernel's side of the syscall entry (arch/syscall.h): the dispatch the entry calls, the work before any return
// to user mode, and user threads started (docs/research/USER_MODE.md).
#pragma once

#include "arch/idt.h"
#include "mm/address_space.h"
#include "sched/thread.h"

#include <stdint.h>

// arch/syscall.h's syscallExitToUser, here: while a reschedule is wanted, interrupts on and the scheduler run, then
// off and the flags read again; a thread a fault marked to die ends there, its exit code the signal (signals proper
// join later).

// Linux's force_sig for a fault in user code (irq/exceptions.h's hook): its line logged, rate-limited as Linux's,
// the thread marked to die on its way back to user mode, as an unhandled signal kills it.
void syscallUserFault(struct InterruptFrame *frame, uint64_t cr2);

// Linux's do_user_addr_fault past its oops checks (irq/exceptions.h's page fault hook), in the current thread's
// space: none in an interrupt handler or a kernel thread (faulthandler_disabled, no mm). Refused, it goes on to the
// user fault or the exception table. Out of memory, a user thread is killed (SIGKILL), as Linux's OOM killer would
// pick it, until there is one; a copy goes on to its fixup, as Linux's.
bool syscallPageFault(struct InterruptFrame *frame, uint64_t cr2);

// A new process's first thread, bound to core, that starts in user mode in space at rip, its stack at rsp: Linux's
// start_thread, its frame at the top of its stack, every register zero. Not queued yet (threadWakeNew); nullptr when
// memory or IDs run out.
struct Thread *userThreadCreateOn(unsigned core, struct AddressSpace *space, uint64_t rip, uint64_t rsp,
                                  const char *name);
