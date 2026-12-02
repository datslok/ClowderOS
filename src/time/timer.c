#include "time/timer.h"

void timerQueueInit(struct TimerQueue *queue, struct TimerDevice device) {
    *queue = (struct TimerQueue){.programmedNs = TIMER_DISARMED, .device = device};
}

static struct TimerEvent *eventOf(struct RbNode *node) {
    return node == nullptr ? nullptr : RB_ENTRY(node, struct TimerEvent, node);
}

// The device set for the earliest deadline, written only when it changed.
static void updateDevice(struct TimerQueue *queue) {
    uint64_t wanted = queue->first == nullptr ? TIMER_DISARMED : queue->first->deadlineNs;
    if (wanted == queue->programmedNs) {
        return;
    }
    queue->programmedNs = wanted;
    if (wanted == TIMER_DISARMED) {
        queue->device.stop(queue->device.context);
    } else {
        queue->device.program(queue->device.context, wanted);
    }
}

static void unlink(struct TimerQueue *queue, struct TimerEvent *event) {
    if (queue->first == event) {
        queue->first = eventOf(rbNext(&event->node));
    }
    rbErase(&queue->tree, &event->node, nullptr);
    event->queued = false;
}

// Right on equal deadlines, so events due together run in the order they were queued.
static void link(struct TimerQueue *queue, struct TimerEvent *event) {
    struct RbNode **place = &queue->tree.root;
    struct RbNode *parent = nullptr;
    bool leftmost = true;
    while (*place != nullptr) {
        parent = *place;
        if (event->deadlineNs < eventOf(parent)->deadlineNs) {
            place = &parent->left;
        } else {
            place = &parent->right;
            leftmost = false;
        }
    }
    rbInsert(&queue->tree, &event->node, parent, place, nullptr);
    event->queued = true;
    if (leftmost) {
        queue->first = event;
    }
}

void timerQueueAdd(struct TimerQueue *queue, struct TimerEvent *event, uint64_t deadlineNs) {
    if (event->queued) {
        unlink(queue, event);
    }
    event->deadlineNs = deadlineNs;
    link(queue, event);
    updateDevice(queue);
}

void timerQueueRemove(struct TimerQueue *queue, struct TimerEvent *event) {
    if (!event->queued) {
        return;
    }
    unlink(queue, event);
    updateDevice(queue);
}

// The one-shot fired, so the device holds nothing; after a stray interrupt it may still hold the earliest deadline,
// which is written again, harmless.
void timerQueueExpire(struct TimerQueue *queue, uint64_t nowNs) {
    queue->programmedNs = TIMER_DISARMED;
    while (queue->first != nullptr && queue->first->deadlineNs <= nowNs) {
        struct TimerEvent *event = queue->first;
        unlink(queue, event);
        event->expire(event, nowNs);
    }
    updateDevice(queue);
}
