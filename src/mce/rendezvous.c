// Intel's broadcast #MC: every online core meets, scans its banks in turn, and the first to arrive (the Monarch)
// grades them all, as Linux's mce_start, mce_end and mce_reign (arch/x86/kernel/cpu/mce/core.c;
// docs/research/NMI_CORES.md). Where we differ: Linux's waits count 100 ns spins (ndelay(SPINUNIT)), which a virtual
// machine can stretch; ours read the kernel's clock, so a timeout is the time it says, and the tests' clock is fake.
#include "mce/internal.h"

#include "lib/bitmap.h"

void mceRendezvousInit(struct MceRendezvous *rendezvous) {
    for (unsigned number = 0; number < rendezvous->possible; number++) {
        bitmapSet(rendezvous->missing, number);
    }
}

uint64_t mceMonarchTimeout_ns(const struct MceCore *core) {
    int timeout_us = core->config->monarchTimeout_us;
    if (timeout_us < 0) {
        timeout_us = intelFromYonah(&core->cpu) ? 1'000'000 : 0;
    }
    return (uint64_t)timeout_us * 1'000;
}

static int load(const int *counter) {
    return __atomic_load_n(counter, __ATOMIC_SEQ_CST);
}

static void store(int *counter, int value) {
    __atomic_store_n(counter, value, __ATOMIC_SEQ_CST);
}

// Linux's wait_for_panic, as a verdict: the glue waits, then panics with it.
static void waitForPanic(struct McePanic *verdict) {
    *verdict = (struct McePanic){.message = "Panicing machine check CPU died", .waitForPanic = true};
}

bool mcePanicVerdict(struct MceCore *core, struct McePanic *verdict, const char *message, struct MceCore *finalCore,
                     const struct MceRecord *final, const char *reason) {
    *verdict =
        (struct McePanic){.message = message, .reason = reason, .finalCore = finalCore, .hasFinal = final != nullptr};
    if (final != nullptr) {
        verdict->final = *final;
    }
    if (core->rendezvous != nullptr && __atomic_add_fetch(&core->rendezvous->panicked, 1, __ATOMIC_SEQ_CST) > 1) {
        waitForPanic(verdict);
    }
    return false;
}

// Linux's mce_timed_out once the time is spent: the missing cores still online named, then the panic.
static void timedOut(struct MceCore *core, const char *message, struct McePanic *verdict) {
    struct MceRendezvous *rendezvous = core->rendezvous;
    BITMAP_FOR_EACH(number, rendezvous->missing, rendezvous->possible) {
        if (!rendezvous->ops->online((unsigned)number)) {
            bitmapClear(rendezvous->missing, number);
        }
    }
    bool missing = !bitmapEmpty(rendezvous->missing, rendezvous->possible);
    mcePanicVerdict(core, verdict, message, nullptr, nullptr, nullptr);
    verdict->notResponding = missing;
}

// Linux's spin loops with mce_timed_out: until done says so, unless another core's #MC panics first (then this core
// waits for its panic) or the deadline passes (message is the panic's). false with *verdict filled.
static bool waitFor(struct MceCore *core, bool (*done)(const struct MceRendezvous *, int), int order,
                    uint64_t deadline_ns, const char *message, struct McePanic *verdict) {
    struct MceRendezvous *rendezvous = core->rendezvous;
    while (!done(rendezvous, order)) {
        if (load(&rendezvous->panicked) != 0) {
            waitForPanic(verdict);
            return false;
        }
        if (rendezvous->ops->now() >= deadline_ns) {
            timedOut(core, message, verdict);
            return false;
        }
        rendezvous->ops->relax();
    }
    return true;
}

static bool allArrived(const struct MceRendezvous *rendezvous, int) {
    return load(&rendezvous->callin) == (int)rendezvous->ops->onlineCount();
}

static bool myTurn(const struct MceRendezvous *rendezvous, int order) {
    return load(&rendezvous->executing) >= order;
}

static bool allScanned(const struct MceRendezvous *rendezvous, int) {
    return load(&rendezvous->executing) > (int)rendezvous->ops->onlineCount();
}

static bool monarchDone(const struct MceRendezvous *rendezvous, int) {
    return load(&rendezvous->executing) == 0;
}

int mceRendezvousStart(struct MceCore *core, bool *noWayOut, struct McePanic *verdict) {
    struct MceRendezvous *rendezvous = core->rendezvous;
    uint64_t timeout_ns = mceMonarchTimeout_ns(core);
    if (rendezvous == nullptr || timeout_ns == 0) {
        return MCE_ORDER_ALONE;
    }
    uint64_t deadline_ns = rendezvous->ops->now() + timeout_ns;
    __atomic_add_fetch(&rendezvous->globalNwo, *noWayOut ? 1 : 0, __ATOMIC_SEQ_CST);
    int order = __atomic_add_fetch(&rendezvous->callin, 1, __ATOMIC_SEQ_CST);
    bitmapClear(rendezvous->missing, core->cpu.cpu);
    if (!waitFor(core, allArrived, 0, deadline_ns, "Timeout: Not all CPUs entered broadcast exception handler",
                 verdict)) {
        return MCE_ORDER_PANIC;
    }
    // In arrival order, so a bank two cores share is seen by the first alone, which clears it.
    if (order == 1) {
        store(&rendezvous->executing, 1);
    } else if (!waitFor(core, myTurn, order, deadline_ns,
                        "Timeout: Subject CPUs unable to finish machine check processing", verdict)) {
        return MCE_ORDER_PANIC;
    }
    *noWayOut = load(&rendezvous->globalNwo) != 0;
    return order;
}

// Linux's mce_reign by the Monarch, every core scanned: the worst error of any core panics, with that core's record;
// no error anywhere is an unknown source, which panics too. Else every core's worst forgotten, for the next #MC.
// Another core's grade is not known to be in recoverable code (Linux grades it without its registers).
static bool reign(struct MceCore *core, struct McePanic *verdict) {
    struct MceRendezvous *rendezvous = core->rendezvous;
    struct MceCore *worstCore = nullptr;
    enum MceSeverity worst = MCE_NO_SEVERITY;
    for (unsigned number = 0; number < rendezvous->possible; number++) {
        struct MceCore *other = rendezvous->ops->core(number);
        if (other != nullptr && other->seenSeverity > worst) {
            worst = other->seenSeverity;
            worstCore = other;
        }
    }
    if (worstCore != nullptr && worst >= MCE_PANIC_SEVERITY) {
        const char *reason = nullptr;
        mceSeverity(core, &worstCore->seen, mceErrorContext(&worstCore->seen, false), true, &reason);
        return mcePanicVerdict(core, verdict, "Fatal machine check", worstCore, &worstCore->seen, reason);
    }
    if (worst <= MCE_KEEP_SEVERITY) {
        return mcePanicVerdict(core, verdict, "Fatal machine check from unknown source", nullptr, nullptr, nullptr);
    }
    for (unsigned number = 0; number < rendezvous->possible; number++) {
        struct MceCore *other = rendezvous->ops->core(number);
        if (other != nullptr) {
            other->seenSeverity = MCE_NO_SEVERITY;
            other->seen = (struct MceRecord){};
        }
    }
    return true;
}

// Linux's reset in mce_end, by the Monarch: every counter back, the Subjects let go last.
static void reset(struct MceRendezvous *rendezvous) {
    store(&rendezvous->globalNwo, 0);
    store(&rendezvous->callin, 0);
    mceRendezvousInit(rendezvous);
    store(&rendezvous->executing, 0);
}

int mceRendezvousEnd(struct MceCore *core, int order, struct McePanic *verdict) {
    struct MceRendezvous *rendezvous = core->rendezvous;
    if (rendezvous == nullptr) {
        return MCE_ORDER_ALONE;
    }
    uint64_t timeout_ns = mceMonarchTimeout_ns(core);
    if (timeout_ns == 0 || order < 0) {
        reset(rendezvous);
        return MCE_ORDER_ALONE;
    }
    uint64_t deadline_ns = rendezvous->ops->now() + timeout_ns;
    __atomic_add_fetch(&rendezvous->executing, 1, __ATOMIC_SEQ_CST);
    if (order != 1) {
        bool done = waitFor(core, monarchDone, 0, deadline_ns,
                            "Timeout: Monarch CPU did not finish machine check processing", verdict);
        return done ? order : MCE_ORDER_PANIC;
    }
    if (!waitFor(core, allScanned, 0, deadline_ns, "Timeout: Monarch CPU unable to finish machine check processing",
                 verdict) ||
        !reign(core, verdict)) {
        return MCE_ORDER_PANIC;
    }
    reset(rendezvous);
    return order;
}
