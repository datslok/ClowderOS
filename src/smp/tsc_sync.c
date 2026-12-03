#include "smp/tsc_sync.h"

#include "arch/cpu.h"

// Linux's FW_BUG prefix (include/linux/printk.h).
#define FW_BUG "[Firmware Bug]: "

// Each half adds itself and waits for the other: the reads start, and end, together.
static void meet(uint32_t *count) {
    __atomic_add_fetch(count, 1, __ATOMIC_ACQ_REL);
    while (__atomic_load_n(count, __ATOMIC_ACQUIRE) < 2) {
        cpuRelax();
    }
}

// As Linux's check_tsc_warp: each read under the lock, so the two cores' reads are ordered in time; a read below the
// other's last one is a warp. A warp seen after the other core saw one since this core's last is a random warp: the
// TSCs go back and forth, so no fixed move would mend them.
uint64_t tscWarpRun(struct TscWarpTest *test, TscRead *read, void *context, uint64_t cycles) {
    meet(&test->started);
    uint64_t start = read(context);
    uint64_t end = start + cycles;
    uint64_t largest = 0;
    unsigned warpsSeen = 0;
    for (uint64_t reads = 0;; reads++) {
        spinLock(&test->lock);
        uint64_t previous = test->lastTsc;
        uint64_t now = read(context);
        test->lastTsc = now;
        spinUnlock(&test->lock);
        // Linux looks at the time every 8 reads.
        if ((reads & 7) == 0 && (now > end || reads > TSC_SYNC_MOST_READS)) {
            break;
        }
        if (previous > now) {
            spinLock(&test->lock);
            uint64_t warp = previous - now;
            if (warp > test->maxWarp) {
                test->maxWarp = warp;
            }
            if (warp > largest) {
                largest = warp;
            }
            if (warpsSeen != test->warps) {
                test->randomWarps = true;
            }
            warpsSeen = ++test->warps;
            spinUnlock(&test->lock);
        }
        cpuRelax();
    }
    meet(&test->stopped);
    return largest;
}

struct TscSyncVerdict tscSyncJudge(const struct TscWarpTest *test, uint64_t newCoreWarp, unsigned triesLeft) {
    if (test->warps == 0) {
        return (struct TscSyncVerdict){.outcome = TSC_SYNC_PASSED};
    }
    if (triesLeft <= 1 || test->randomWarps) {
        return (struct TscSyncVerdict){.outcome = TSC_SYNC_FAILED};
    }
    int64_t adjustBy = newCoreWarp != 0 ? (int64_t)newCoreWarp : -(int64_t)test->maxWarp;
    return (struct TscSyncVerdict){.outcome = TSC_SYNC_AGAIN, .adjustBy = adjustBy};
}

// Packages are few (one on a desktop), so a list walk.
static const size_t *referenceOf(const struct TscSyncPackages *passed, uint32_t package) {
    for (size_t index = 0; index < passed->count; index++) {
        if (passed->packages[index] == package) {
            return &passed->references[index];
        }
    }
    return nullptr;
}

struct TscSyncChoice tscSyncChoose(const struct TscSyncPackages *passed, uint32_t package, bool hasAdjust,
                                   bool reliable) {
    const size_t *reference = referenceOf(passed, package);
    if (hasAdjust && reference != nullptr) {
        return (struct TscSyncChoice){.step = TSC_SYNC_COPY, .reference = *reference};
    }
    if (reliable) {
        return (struct TscSyncChoice){.step = TSC_SYNC_NONE};
    }
    return (struct TscSyncChoice){.step = TSC_SYNC_TEST,
                                  .ms = reference != nullptr ? TSC_SYNC_SIBLING_MS : TSC_SYNC_MS};
}

void tscSyncPassed(struct TscSyncPackages *passed, uint32_t package, size_t core) {
    if (referenceOf(passed, package) != nullptr || passed->count >= passed->capacity) {
        return;
    }
    passed->packages[passed->count] = package;
    passed->references[passed->count] = core;
    passed->count++;
}

// Linux's next check a second on (jiffies + HZ).
static constexpr uint64_t VERIFY_EVERY_NS = 1'000'000'000;

bool tscAdjustVerify(struct TscAdjustKeep *keep, unsigned core, uint64_t now_ns, int64_t (*current)(void),
                     void (*restore)(int64_t value), struct Log *log) {
    if (now_ns < keep->nextCheck_ns) {
        return false;
    }
    keep->nextCheck_ns = now_ns + VERIFY_EVERY_NS;
    int64_t value = current();
    if (value == keep->adjusted) {
        return false;
    }
    restore(keep->adjusted);
    if (!keep->warned) {
        logWriteTo(log, LOG_WARNING, FW_BUG "TSC ADJUST differs: CPU%u %lld --> %lld. Restoring", core,
                   (long long)value, (long long)keep->adjusted);
        keep->warned = true;
    }
    return true;
}
