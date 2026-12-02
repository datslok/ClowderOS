#include "smp/start.h"

#include "arch/cpu.h"

static bool reached(const struct SmpCoreStart *start, uint32_t step) {
    return __atomic_load_n(&start->step, __ATOMIC_ACQUIRE) >= step;
}

// The cores go in parallel, so waiting for each in turn costs no more than the slowest; those counted are not
// looked at again.
size_t smpWaitForStep(struct SmpCoreStart *const starts[], size_t count, uint32_t step, uint64_t (*now)(void),
                      uint64_t timeout_ns) {
    size_t done = 0;
    uint64_t start_ns = now();
    while (true) {
        while (done < count && reached(starts[done], step)) {
            done++;
        }
        if (done == count) {
            return 0;
        }
        if (now() - start_ns >= timeout_ns) {
            break;
        }
        cpuRelax();
    }
    size_t missing = 0;
    for (size_t index = done; index < count; index++) {
        missing += !reached(starts[index], step);
    }
    return missing;
}
