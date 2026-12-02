#include "smp/start.h"

#include "arch/cpu.h"

// The cores arrive in parallel, so waiting for each in turn costs no more than the slowest; those counted are not
// looked at again.
size_t smpWaitForArrivals(struct SmpCoreStart *const starts[], size_t count, uint64_t (*now)(void),
                          uint64_t timeout_ns) {
    size_t arrivedBefore = 0;
    uint64_t start_ns = now();
    while (true) {
        while (arrivedBefore < count && __atomic_load_n(&starts[arrivedBefore]->arrived, __ATOMIC_ACQUIRE) != 0) {
            arrivedBefore++;
        }
        if (arrivedBefore == count) {
            return 0;
        }
        if (now() - start_ns >= timeout_ns) {
            break;
        }
        cpuRelax();
    }
    size_t missing = 0;
    for (size_t index = arrivedBefore; index < count; index++) {
        missing += __atomic_load_n(&starts[index]->arrived, __ATOMIC_ACQUIRE) == 0;
    }
    return missing;
}
