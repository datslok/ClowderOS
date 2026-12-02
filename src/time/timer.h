// A core's timer events in deadline order, Linux's timerqueue: a red-black tree with its earliest node kept, so the
// interrupt finds what is due at once and the hardware is set for the earliest deadline only (docs/research/TIME.md).
// The hardware is written only when that earliest deadline changes; nothing queued, nothing armed: an idle core takes
// no interrupt at all. Pure: the hardware is the caller's device, so tests use a fake one.
#pragma once

#include "lib/rbtree.h"

#include <stdint.h>

struct TimerEvent;
typedef void TimerExpire(struct TimerEvent *event, uint64_t nowNs);

// Filled by the caller, then owned by the queue while it is queued.
struct TimerEvent {
    struct RbNode node;
    uint64_t deadlineNs;
    // Runs from the timer's interrupt, the event already off the queue: it may queue it again, for a later time.
    TimerExpire *expire;
    bool queued;
};

// The one-shot hardware behind a queue: program arms it for the clock's absolute time deadlineNs, replacing what it
// held; stop disarms it. A past deadline fires at once. An early or stray interrupt is harmless: the queue checks the
// time.
struct TimerDevice {
    void (*program)(void *context, uint64_t deadlineNs);
    void (*stop)(void *context);
    void *context;
};

// What the device holds: nothing.
static constexpr uint64_t TIMER_DISARMED = UINT64_MAX;

struct TimerQueue {
    struct RbTree tree;
    struct TimerEvent *first;
    uint64_t programmedNs;
    struct TimerDevice device;
};

void timerQueueInit(struct TimerQueue *queue, struct TimerDevice device);

// Queues event for deadlineNs, after any with the same deadline; an event already queued moves.
void timerQueueAdd(struct TimerQueue *queue, struct TimerEvent *event, uint64_t deadlineNs);

// Takes event off the queue; nothing when it is not on it.
void timerQueueRemove(struct TimerQueue *queue, struct TimerEvent *event);

// The timer's interrupt: each event due by nowNs runs, earliest first, then the device is set for the next. An
// interrupt with nothing due (a clamped wait ran out, a stray one) only sets the device again.
void timerQueueExpire(struct TimerQueue *queue, uint64_t nowNs);
