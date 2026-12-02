#include "log/deferred.h"

// No lock: deferred logs are readied at boot, before any NMI is taken, and only read after.
static struct DeferredLog *everyDeferred;

static void empty(struct Log *ring) {
    ring->buffer = (struct LogBuffer){.storage = ring->buffer.storage, .size = ring->buffer.size};
}

void deferredLogInit(struct DeferredLog *deferred, char *storage, size_t size, const struct Log *clockFrom) {
    size_t half = size / 2;
    deferred->rings[0] = (struct Log){.buffer = {.storage = storage, .size = half}};
    deferred->rings[1] = (struct Log){.buffer = {.storage = storage + half, .size = half}};
    deferred->active = 0;
    deferred->clockFrom = clockFrom;
    for (struct DeferredLog *listed = everyDeferred; listed != nullptr; listed = listed->next) {
        if (listed == deferred) {
            return;
        }
    }
    deferred->next = everyDeferred;
    everyDeferred = deferred;
}

struct Log *deferredLogTarget(struct DeferredLog *deferred) {
    struct Log *ring = &deferred->rings[__atomic_load_n(&deferred->active, __ATOMIC_RELAXED)];
    ring->clock_ns = deferred->clockFrom->clock_ns;
    return ring;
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
// writes the other one, which the last copy emptied.
void deferredLogFlush(struct DeferredLog *deferred, struct Log *into) {
    unsigned old = deferred->active;
    __atomic_store_n(&deferred->active, old ^ 1, __ATOMIC_RELAXED);
    __atomic_signal_fence(__ATOMIC_SEQ_CST);
    copy(&deferred->rings[old], into);
}

void deferredLogFlushAll(struct Log *into) {
    for (struct DeferredLog *deferred = everyDeferred; deferred != nullptr; deferred = deferred->next) {
        if (deferredLogPending(deferred)) {
            deferredLogFlush(deferred, into);
        }
    }
}
