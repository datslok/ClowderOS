// Stopping every other core, as Linux's native_stop_other_cpus and stop_this_cpu (docs/research/NMI_CORES.md): a
// panic's first step once it has claimed the machine. Pure: the sends and the clock come through ops, so the tests
// run it; the kernel's glue is smp/kernel_stop.c. Cost: nothing until a core stops the others.
#pragma once

#include <stddef.h>
#include <stdint.h>

// Linux's waits: 1 s for the stop vector, then 10 ms for the NMIs.
static constexpr uint64_t SMP_STOP_WAIT_NS = 1'000'000'000;
static constexpr uint64_t SMP_STOP_NMI_WAIT_NS = 10'000'000;

struct SmpStopOps {
    // A fixed interrupt on the stop vector, and an NMI, to the core apicId.
    void (*sendStop)(uint32_t apicId);
    void (*sendNmi)(uint32_t apicId);
    uint64_t (*now)(void);
};

struct SmpStop {
    const struct SmpStopOps *ops;
    // possible bits each: the cores online (Linux's cpu_online_mask) and those yet to stop (its cpus_stop_mask).
    uint64_t *online;
    uint64_t *pending;
    const uint32_t *apicIds;
    unsigned possible;
    // The core stopping the others (Linux's stopping_cpu), -1 until one does.
    int stopping;
    // Linux's nonmi_ipi: no NMIs to cores the stop vector did not stop.
    bool noNmi;
    // Added to the stop vector's second by a boot test, as the host may stop QEMU for longer; 0 otherwise.
    uint64_t testWait_ns;
};

struct SmpStopResult {
    // false for every caller but the first, which alone stops the others.
    bool first;
    // Some core needed an NMI: Linux's "Shutting down cpus with NMI", which the panic writes once the cores are
    // stopped (as no line is written while other cores run).
    bool byNmi;
    // The cores that never stopped.
    unsigned left;
};

// Linux's native_stop_other_cpus(wait 0) from the core self: the stop vector to every other online core, up to 1 s for
// them to stop, then (unless noNmi) an NMI to each left, up to 10 ms. Only the first caller stops anyone.
struct SmpStopResult smpStopOthers(struct SmpStop *stop, unsigned self);

// Whether the NMI on core is a stop: another core is stopping the others (Linux's smp_stop_nmi_callback).
bool smpStopWanted(const struct SmpStop *stop, unsigned core);

// Linux's stop_this_cpu's bookkeeping for core: offline, and no longer waited for.
void smpStopMark(struct SmpStop *stop, unsigned core);
