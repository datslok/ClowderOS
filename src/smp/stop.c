#include "smp/stop.h"

#include "lib/bitmap.h"

// Waits until every core in pending has stopped or wait_ns has passed: whether they all did.
static bool waitStopped(const struct SmpStop *stop, uint64_t wait_ns) {
    uint64_t start = stop->ops->now();
    while (!bitmapEmpty(stop->pending, stop->possible)) {
        if (stop->ops->now() - start >= wait_ns) {
            return false;
        }
    }
    return true;
}

static unsigned countPending(const struct SmpStop *stop) {
    return (unsigned)bitmapCount(stop->pending, stop->possible);
}

// One send a core rather than Linux's all-but-self shorthand, which Linux too uses only once every present core is
// online: a core left asleep or parked must not be sent the vector.
struct SmpStopResult smpStopOthers(struct SmpStop *stop, unsigned self) {
    int none = -1;
    if (!__atomic_compare_exchange_n(&stop->stopping, &none, (int)self, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        return (struct SmpStopResult){};
    }
    BITMAP_FOR_EACH(core, stop->online, stop->possible) {
        if (core != self) {
            bitmapSet(stop->pending, core);
        }
    }
    BITMAP_FOR_EACH(core, stop->pending, stop->possible) {
        stop->ops->sendStop(stop->apicIds[core]);
    }
    struct SmpStopResult result = {.first = true};
    if (waitStopped(stop, SMP_STOP_WAIT_NS + stop->testWait_ns) || stop->noNmi) {
        result.left = countPending(stop);
        return result;
    }
    result.byNmi = true;
    BITMAP_FOR_EACH(core, stop->pending, stop->possible) {
        stop->ops->sendNmi(stop->apicIds[core]);
    }
    waitStopped(stop, SMP_STOP_NMI_WAIT_NS);
    result.left = countPending(stop);
    return result;
}

bool smpStopWanted(const struct SmpStop *stop, unsigned core) {
    int stopping = __atomic_load_n(&stop->stopping, __ATOMIC_ACQUIRE);
    return stopping >= 0 && (unsigned)stopping != core;
}

void smpStopMark(struct SmpStop *stop, unsigned core) {
    bitmapClear(stop->online, core);
    bitmapClear(stop->pending, core);
}
