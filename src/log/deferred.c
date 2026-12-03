#include "log/deferred.h"

#include "arch/cpu.h"
#include "log/panic.h"

// Pushed by one compare-exchange, as cores ready theirs at once while they start; never removed, so a reader follows
// it without a lock.
static struct DeferredLog *everyDeferred;

static void empty(struct Log *ring) {
    ring->buffer = (struct LogBuffer){.storage = ring->buffer.storage, .size = ring->buffer.size};
}

void deferredLogInit(struct DeferredLog *deferred, char *storage, size_t size, unsigned core,
                     const struct Log *clockFrom) {
    size_t half = size / 2;
    deferred->rings[0] = (struct Log){.buffer = {.storage = storage, .size = half}};
    deferred->rings[1] = (struct Log){.buffer = {.storage = storage + half, .size = half}};
    deferred->active = 0;
    deferred->writing = false;
    deferred->copying = false;
    deferred->core = core;
    deferred->clockFrom = clockFrom;
    struct DeferredLog *head = __atomic_load_n(&everyDeferred, __ATOMIC_ACQUIRE);
    for (struct DeferredLog *listed = head; listed != nullptr; listed = listed->next) {
        if (listed == deferred) {
            return;
        }
    }
    do {
        deferred->next = head;
    } while (!__atomic_compare_exchange_n(&everyDeferred, &head, deferred, true, __ATOMIC_RELEASE, __ATOMIC_ACQUIRE));
}

// The mark before the ring is chosen, both sequentially consistent, against the copying core's switch then read of
// the mark: either it sees the batch, or the batch sees its switch and writes the other ring.
struct Log *deferredLogBegin(struct DeferredLog *deferred) {
    __atomic_store_n(&deferred->writing, true, __ATOMIC_SEQ_CST);
    struct Log *ring = &deferred->rings[__atomic_load_n(&deferred->active, __ATOMIC_SEQ_CST)];
    ring->clock_ns = deferred->clockFrom->clock_ns;
    return ring;
}

void deferredLogEnd(struct DeferredLog *deferred) {
    __atomic_store_n(&deferred->writing, false, __ATOMIC_RELEASE);
}

bool deferredLogPending(const struct DeferredLog *deferred) {
    return deferred->rings[0].buffer.nextSequence != 0 || deferred->rings[1].buffer.nextSequence != 0;
}

// The record on the stack, as the log's own flush keeps it: a static one would be torn by a panic's copy coming in
// the middle of an interrupt's.
static void copy(struct Log *ring, struct Log *into) {
    struct LogRecord record;
    if (ring->buffer.firstSequence != 0) {
        logWriteTo(into, LOG_WARNING, "** %llu log lines dropped **", (unsigned long long)ring->buffer.firstSequence);
    }
    struct LogCursor cursor = logBufferOldest(&ring->buffer);
    uint64_t dropped = 0;
    while (logBufferRead(&ring->buffer, &cursor, &record, &dropped)) {
        logWriteRecord(into, record.level, record.time_ns, record.text, record.length);
    }
    empty(ring);
}

// The ring that was taking lines is switched out first, the compiler kept from reading it before: an NMI from here on
// writes the other one, which the last copy emptied. Returns the ring switched out.
static unsigned switchRings(struct DeferredLog *deferred) {
    unsigned old = __atomic_load_n(&deferred->active, __ATOMIC_RELAXED);
    __atomic_store_n(&deferred->active, old ^ 1, __ATOMIC_SEQ_CST);
    __atomic_signal_fence(__ATOMIC_SEQ_CST);
    return old;
}

static bool claim(struct DeferredLog *deferred) {
    return !__atomic_exchange_n(&deferred->copying, true, __ATOMIC_ACQUIRE);
}

static void release(struct DeferredLog *deferred) {
    __atomic_store_n(&deferred->copying, false, __ATOMIC_RELEASE);
}

void deferredLogFlush(struct DeferredLog *deferred, struct Log *into) {
    int panicking = panicCoreNow();
    if ((panicking >= 0 && (unsigned)panicking != deferred->core) || !claim(deferred)) {
        return;
    }
    copy(&deferred->rings[switchRings(deferred)], into);
    release(deferred);
}

// Until done says so or DEFERRED_LOG_WAIT_NS has passed on deferred's clock: whether it did. Without a clock yet,
// one look.
static bool waitFor(struct DeferredLog *deferred, bool (*done)(struct DeferredLog *deferred)) {
    uint64_t (*clock_ns)(void) = deferred->clockFrom->clock_ns;
    uint64_t start = clock_ns != nullptr ? clock_ns() : 0;
    while (!done(deferred)) {
        if (clock_ns == nullptr || clock_ns() - start >= DEFERRED_LOG_WAIT_NS) {
            return false;
        }
        cpuRelax();
    }
    return true;
}

static bool batchEnded(struct DeferredLog *deferred) {
    return !__atomic_load_n(&deferred->writing, __ATOMIC_SEQ_CST);
}

// A writer still in its batch past the wait: the rings switched back, so the next copy reads the ring it wrote.
bool deferredLogFlushFrom(struct DeferredLog *deferred, struct Log *into) {
    if (!waitFor(deferred, claim)) {
        return false;
    }
    unsigned old = switchRings(deferred);
    if (!waitFor(deferred, batchEnded)) {
        __atomic_store_n(&deferred->active, old, __ATOMIC_SEQ_CST);
        release(deferred);
        return false;
    }
    copy(&deferred->rings[old], into);
    release(deferred);
    return true;
}

// The panicking core's own: no claim, as the panic may have come in the middle of a copy on this core, which will
// never end; lines the ring switched out still holds come first.
void deferredLogFlushCore(struct Log *into, unsigned core) {
    for (struct DeferredLog *deferred = everyDeferred; deferred != nullptr; deferred = deferred->next) {
        if (deferred->core != core || !deferredLogPending(deferred)) {
            continue;
        }
        unsigned old = switchRings(deferred);
        copy(&deferred->rings[old ^ 1], into);
        copy(&deferred->rings[old], into);
    }
}

void deferredLogFlushOthers(struct Log *into, unsigned core) {
    for (struct DeferredLog *deferred = everyDeferred; deferred != nullptr; deferred = deferred->next) {
        if (deferred->core != core && deferredLogPending(deferred)) {
            deferredLogFlushFrom(deferred, into);
        }
    }
}
