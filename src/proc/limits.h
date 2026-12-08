// A process's resource limits (docs/research/PROCESSES.md), Linux v6.12's signal->rlim and do_prlimit (kernel/sys.c).
#pragma once

#include "arch/spinlock.h"
#include "lib/resource_limit.h"

#include <stdint.h>

struct Limits {
    // Held to change a limit, so its two values change together; limitsRead goes without.
    struct SpinLock lock;
    struct ResourceLimit values[RLIM_NLIMITS];
};

// Linux's INIT_RLIMITS, with fork_init's limit on processes and pending signals from the RAM: once, at boot, before
// the first process.
void limitsSetDefaults(uint64_t ramPages);

struct ResourceLimit limitsDefault(enum LimitedResource resource);

// The defaults, for a process the kernel starts.
void limitsStart(struct Limits *limits);

// Linux's rlimit() and rlimit_max(): each value read whole, without the lock.
struct ResourceLimit limitsRead(const struct Limits *limits, enum LimitedResource resource);

// do_prlimit: the limit before in *old and *new set, either nullptr for not wanted. 0; nothing changed: -EINVAL for an
// unknown resource or a soft limit over the hard one, -EPERM for more open files than any process may have.
int limitsChange(struct Limits *limits, unsigned resource, const struct ResourceLimit *new, struct ResourceLimit *old);
