// Lines from code that may have come in the middle of a write to the kernel's log, and so may not write it: an NMI, a
// machine check (docs/research/NMI_MCE.md). They go into one of two small rings, each a log with no console, and are
// copied into the kernel's log later, from where writing it is safe (an interrupt the code raises, irq/work.h), with
// the times and levels they were written with: Linux's old printk_nmi buffers, and its machine-check pool. While one
// ring is copied the other takes new lines; the switch is one store, so an NMI in the middle of a copy writes only
// the other ring. So each DeferredLog has one writing context, on one core.
//
// Another core copies it too, when its own never will: a core stuck with interrupts off, whose NMI backtrace the
// requester copies, or a panic (docs/architecture/stop.md). The writer marks each batch of lines it writes; the other
// core switches the rings, then waits for the batch to end before it reads, so no line is read half-written. One core
// copies at a time. Cost: a line's bytes twice, and two atomic stores a batch.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "log/log.h"

// How long another core waits for a batch to end, or for a copy on the log's own core: a batch is one NMI's lines,
// microseconds; ours, as long as the stop's NMI wait (smp/stop.h). A core still writing past it is stuck: its lines
// stay, for a later copy.
static constexpr uint64_t DEFERRED_LOG_WAIT_NS = 10'000'000;

struct DeferredLog {
    struct Log rings[2];
    // The ring lines go to now.
    unsigned active;
    // Set from deferredLogBegin to deferredLogEnd.
    bool writing;
    // Set while a core copies it.
    bool copying;
    // The core its context runs on.
    unsigned core;
    // Whose clock stamps the lines, and times the waits.
    const struct Log *clockFrom;
    // In the list a panic copies.
    struct DeferredLog *next;
};

// Ready on storage of size bytes, half for each ring, written on core, its lines stamped by clockFrom's clock; added
// to the list a panic copies, once however often it is readied.
void deferredLogInit(struct DeferredLog *deferred, char *storage, size_t size, unsigned core,
                     const struct Log *clockFrom);

// A batch of lines from deferred's own context: the log to write them to, marked as written until deferredLogEnd.
// Batches do not nest.
struct Log *deferredLogBegin(struct DeferredLog *deferred);
void deferredLogEnd(struct DeferredLog *deferred);

// Whether lines wait to be copied.
bool deferredLogPending(const struct DeferredLog *deferred);

// Copies the waiting lines into into, oldest first, with their times and levels, after a line saying how many the
// ring lost when it filled; then empties the ring. On deferred's core, from outside its writing context; left while
// another core copies it, or while another core panics (the panic copies it, after its call trace).
void deferredLogFlush(struct DeferredLog *deferred, struct Log *into);

// The same from another core: waits up to DEFERRED_LOG_WAIT_NS for a copy on deferred's core to end, and again for
// the writer's batch; false, nothing read, when either is still going.
bool deferredLogFlushFrom(struct DeferredLog *deferred, struct Log *into);

// A panic's copies: every deferred log of core, the panicking one, before its report (whatever copy it interrupted
// on its own core); then every other core's, after its call trace, so an NMI's last words are not lost with it.
void deferredLogFlushCore(struct Log *into, unsigned core);
void deferredLogFlushOthers(struct Log *into, unsigned core);
