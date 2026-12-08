// The kernel's side of processes (proc/process.h): made and freed by kmalloc.
#include "log/log.h"
#include "mm/slab.h"
#include "proc/process.h"

void processFree(struct Process *process) {
    kfree(process);
}

// Linux's refcount_warn_saturate, its WARN_ONCE: the first misuse logged, the process leaked.
void processReferenceBroken(const struct Process *process, const char *problem) {
    static bool warned;
    if (!__atomic_exchange_n(&warned, true, __ATOMIC_RELAXED)) {
        logWarning("refcount_t: %s (process %u)", problem, process->id);
    }
}
