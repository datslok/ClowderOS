// A process: what its threads share (docs/research/PROCESSES.md), apart from their address space, which two processes
// may share (vfork). Linux's signal_struct and the group's ID. Pure: the free and the warning are the caller's.
#pragma once

#include "lib/refcount.h"
#include "proc/limits.h"
#include "sched/thread.h"

#include <stdint.h>

struct Process {
    // One a thread, until its struct is freed (processPut, sched/thread.h): whoever holds a thread may look into its
    // process, as Linux's signal_struct.
    struct Refcount references;
    // Its first thread's ID, Linux's tgid: what getpid answers.
    uint32_t id;
    struct Limits limits;
};

// A process begun by its first thread, made and not yet queued, whose reference it takes; its limits the defaults.
void processStart(struct Process *process, struct Thread *thread);

// Linux's do_exit: the running thread ends with exitCode.
[[noreturn]] void processExit(int exitCode);

// Linux's rlimit(): the running thread's process's limit; a kernel thread's is the default.
struct ResourceLimit processLimit(enum LimitedResource resource);

// Defined by the caller (the kernel's proc/kernel_process.c, the tests' fake): a process no thread holds given back;
// a reference count misused, problem in Linux's words.
void processFree(struct Process *process);
void processReferenceBroken(const struct Process *process, const char *problem);
