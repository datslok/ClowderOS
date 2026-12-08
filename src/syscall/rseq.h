// rseq(2), restartable sequences, Linux v7.4's kernel/rseq.c and include/linux/rseq_entry.h (docs/research/RSEQ.md): a
// thread's core kept in its own memory, and a thread that lost its core inside a critical section sent to start over.
#pragma once

#include "arch/idt.h"
#include "sched/thread.h"

// For a registered thread switched out since it was last in user mode, on its way back there on core: the core written
// to its area, and frame moved to its critical section's abort address if an interrupt left it inside one. False when
// user memory could not be reached or the section is refused; calling again is safe. With interrupts off no page is
// brought in, so false there means try again with them on; false then is SIGSEGV.
bool rseqResume(struct Thread *thread, struct InterruptFrame *frame, uint32_t core);
