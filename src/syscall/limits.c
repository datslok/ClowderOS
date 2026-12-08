// The calls about a process's limits, Linux v6.12's kernel/sys.c: prlimit64(2), getrlimit(2), setrlimit(2). Their
// struct rlimit is x86-64's struct rlimit64. The resource is an unsigned int in Linux: the register's upper half is
// ignored.
#include "arch/user_access.h"
#include "lib/errno.h"
#include "proc/process.h"
#include "sched/kernel_sched.h"
#include "syscall/handlers.h"

// A kernel thread has no process: it answers the defaults, and a change is checked but kept by nobody, where Linux
// keeps one that nothing reads.
static int change(const struct Thread *thread, unsigned resource, const struct ResourceLimit *new,
                  struct ResourceLimit *old) {
    if (thread->process != nullptr) {
        return limitsChange(&thread->process->limits, resource, new, old);
    }
    struct Limits limits;
    limitsStart(&limits);
    return limitsChange(&limits, resource, new, old);
}

// The old limits are copied out after the change, as Linux: a bad address there is -EFAULT with the new ones set.
// Every program is root until credentials exist, so it may change any other's (check_prlimit_permission).
int64_t sysPrlimit64(struct InterruptFrame *frame) {
    uint32_t id = (uint32_t)syscallArgument(frame, 0);
    unsigned resource = (unsigned)syscallArgument(frame, 1);
    uint64_t newAddress = syscallArgument(frame, 2);
    uint64_t oldAddress = syscallArgument(frame, 3);
    struct ResourceLimit new;
    struct ResourceLimit old;
    if (newAddress != 0 && copyFromUser(&new, newAddress, sizeof(new)) != 0) {
        return -EFAULT;
    }
    struct Thread *found = id != 0 ? threadFind(id) : nullptr;
    if (id != 0 && found == nullptr) {
        return -ESRCH;
    }
    int error = change(found != nullptr ? found : currentThread(), resource, newAddress != 0 ? &new : nullptr, &old);
    if (found != nullptr) {
        threadPut(found);
    }
    if (error == 0 && oldAddress != 0 && copyToUser(oldAddress, &old, sizeof(old)) != 0) {
        return -EFAULT;
    }
    return error;
}

int64_t sysGetrlimit(struct InterruptFrame *frame) {
    struct ResourceLimit limit;
    int error = change(currentThread(), (unsigned)syscallArgument(frame, 0), nullptr, &limit);
    if (error != 0) {
        return error;
    }
    return copyToUser(syscallArgument(frame, 1), &limit, sizeof(limit)) != 0 ? -EFAULT : 0;
}

int64_t sysSetrlimit(struct InterruptFrame *frame) {
    struct ResourceLimit limit;
    if (copyFromUser(&limit, syscallArgument(frame, 1), sizeof(limit)) != 0) {
        return -EFAULT;
    }
    return change(currentThread(), (unsigned)syscallArgument(frame, 0), &limit, nullptr);
}
