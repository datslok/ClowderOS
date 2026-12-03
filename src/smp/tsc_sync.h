// Linux's check that every core's TSC agrees (arch/x86/kernel/tsc_sync.c; docs/research/SMP.md): as a core starts, it
// and a core already running read the TSC in turns under one lock; a read lower than the other's last is a warp. With
// TSC_ADJUST (MSR 0x3b) the new core moves its TSC by the warp and tries again. A warp left parks the core (the user's
// choice, Dec 3, 2026), where Linux moves every core to a slower clock. Pure: the TSC and the MSR come through the
// caller, so the Windows tests run both halves on threads with a planted warp.
#pragma once

#include "arch/spinlock.h"
#include "log/log.h"

#include <stddef.h>
#include <stdint.h>

// Linux's numbers: 20 ms a run, 2 ms when the core's package has a core running; a run also ends after 10,000,000
// reads; 3 runs with TSC_ADJUST to move by, 1 without.
static constexpr unsigned TSC_SYNC_MS = 20;
static constexpr unsigned TSC_SYNC_SIBLING_MS = 2;
static constexpr uint64_t TSC_SYNC_MOST_READS = 10'000'000;
static constexpr unsigned TSC_SYNC_TRIES = 3;

// One run's shared state, zeroed before it (Linux's file-scope sync_lock, last_tsc, max_warp, nr_warps, random_warps).
struct TscWarpTest {
    struct SpinLock lock;
    uint64_t lastTsc;
    uint64_t maxWarp;
    unsigned warps;
    bool randomWarps;
    // Each half adds itself here and waits for the other, before the reads and after (Linux's start_count, stop_count).
    uint32_t started;
    uint32_t stopped;
};

typedef uint64_t TscRead(void *context);

// One core's half of a run (Linux's check_tsc_warp between its meetings): reads in turns under the lock for cycles of
// the TSC or TSC_SYNC_MOST_READS reads. Returns the largest step back this core saw, 0 for none. Both cores call it.
uint64_t tscWarpRun(struct TscWarpTest *test, TscRead *read, void *context, uint64_t cycles);

enum TscSyncOutcome : uint8_t { TSC_SYNC_PASSED, TSC_SYNC_AGAIN, TSC_SYNC_FAILED };

struct TscSyncVerdict {
    enum TscSyncOutcome outcome;
    // For TSC_SYNC_AGAIN: what the new core adds to its TSC_ADJUST, its own warp (it was behind), else minus the
    // other's (it was ahead).
    int64_t adjustBy;
};

// After a run, Linux's check_tsc_sync_source and _target: passed with no warp; failed on the last try (triesLeft
// counts this one) or with warps seen back and forth; else again, moved by adjustBy.
struct TscSyncVerdict tscSyncJudge(const struct TscWarpTest *test, uint64_t newCoreWarp, unsigned triesLeft);

// The packages a core has passed in (or the boot core's), each with that core: who a new core of the same package
// takes its TSC_ADJUST from. capacity is the cores there can be.
struct TscSyncPackages {
    uint32_t *packages;
    size_t *references;
    size_t count;
    size_t capacity;
};

enum TscSyncStep : uint8_t {
    // Nothing: tsc=reliable without TSC_ADJUST.
    TSC_SYNC_NONE,
    // Take the reference core's TSC_ADJUST, as Linux's cores after a package's first: no run.
    TSC_SYNC_COPY,
    // Runs, for ms each.
    TSC_SYNC_TEST,
};

struct TscSyncChoice {
    enum TscSyncStep step;
    unsigned ms;
    // For TSC_SYNC_COPY: the core whose value to take.
    size_t reference;
};

// Linux's choice for a core starting in package: with TSC_ADJUST, a package that has a core passed copies its value
// and runs nothing; otherwise a run, 2 ms when the package has a core running, 20 ms when not; none with reliable
// (tsc=reliable), though a copy still happens.
struct TscSyncChoice tscSyncChoose(const struct TscSyncPackages *passed, uint32_t package, bool hasAdjust,
                                   bool reliable);

// Records core as passed in package, its package's reference from now on if it has none.
void tscSyncPassed(struct TscSyncPackages *passed, uint32_t package, size_t core);

// A core's TSC_ADJUST kept as set (Linux's tsc_adjust per CPU): its value, when to look again, whether it warned.
struct TscAdjustKeep {
    int64_t adjusted;
    uint64_t nextCheck_ns;
    bool warned;
};

// Linux's tsc_verify_tsc_adjust, from idle: at most once a second, the MSR read again (current) and, when firmware
// changed it, written back (restore) with Linux's FW_BUG line the first time. True when it was restored.
bool tscAdjustVerify(struct TscAdjustKeep *keep, unsigned core, uint64_t now_ns, int64_t (*current)(void),
                     void (*restore)(int64_t value), struct Log *log);
