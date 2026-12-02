// Lines from code that may have come in the middle of a write to the kernel's log, and so may not write it: an NMI, a
// machine check (docs/research/NMI_MCE.md). They go into one of two small rings, each a log with no console, and are
// copied into the kernel's log later, from where writing it is safe (an interrupt the code raises, irq/work.h), with
// the times and levels they were written with: Linux's old printk_nmi buffers, and its machine-check pool. While one
// ring is copied the other takes new lines; the switch is one store, so an NMI in the middle of a copy writes only
// the other ring. So each DeferredLog has one writing context, on the core that copies it. Cost: a line's bytes twice.
#pragma once

#include <stddef.h>

#include "log/log.h"

struct DeferredLog {
    struct Log rings[2];
    // The ring lines go to now.
    unsigned active;
    // Whose clock stamps the lines.
    const struct Log *clockFrom;
    // In the list a panic copies.
    struct DeferredLog *next;
};

// Ready on storage of size bytes, half for each ring, its lines stamped by clockFrom's clock; added to the list a
// panic copies, once however often it is readied.
void deferredLogInit(struct DeferredLog *deferred, char *storage, size_t size, const struct Log *clockFrom);

// The log to write to now, from deferred's own context.
struct Log *deferredLogTarget(struct DeferredLog *deferred);

// Whether lines wait to be copied.
bool deferredLogPending(const struct DeferredLog *deferred);

// Copies the waiting lines into into, oldest first, with their times and levels, after a line saying how many the
// ring lost when it filled; then empties the ring. On deferred's core, from outside its writing context.
void deferredLogFlush(struct DeferredLog *deferred, struct Log *into);

// Every deferred log copied into into: a panic's first step, so the lines an NMI wrote just before are not lost.
void deferredLogFlushAll(struct Log *into);
