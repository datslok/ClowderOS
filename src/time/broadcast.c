#include "time/broadcast.h"

#include "time/timer.h"

void broadcastInit(struct Broadcast *broadcast, uint64_t *deadlines, unsigned cores, struct BroadcastOps ops) {
    *broadcast = (struct Broadcast){.deadlines = deadlines, .cores = cores, .armedNs = TIMER_DISARMED, .ops = ops};
    for (unsigned core = 0; core < cores; core++) {
        deadlines[core] = TIMER_DISARMED;
    }
}

void broadcastSet(struct Broadcast *broadcast, unsigned core, uint64_t deadlineNs) {
    uint64_t flags = spinLockIrqSave(&broadcast->lock);
    broadcast->deadlines[core] = deadlineNs;
    if (deadlineNs < broadcast->armedNs) {
        broadcast->armedNs = deadlineNs;
        broadcast->ops.program(broadcast->ops.context, deadlineNs);
    }
    spinUnlockIrqRestore(&broadcast->lock, flags);
}

// Linux's tick_handle_oneshot_broadcast: the due cores woken, the earliest of the rest armed. A due core's slot is
// emptied here, so it is not woken twice; its queue writes its next deadline from its own interrupt.
bool broadcastExpire(struct Broadcast *broadcast, unsigned self, uint64_t nowNs) {
    spinLock(&broadcast->lock);
    bool selfDue = false;
    uint64_t next = TIMER_DISARMED;
    for (unsigned core = 0; core < broadcast->cores; core++) {
        uint64_t deadline = broadcast->deadlines[core];
        if (deadline > nowNs) {
            next = deadline < next ? deadline : next;
            continue;
        }
        broadcast->deadlines[core] = TIMER_DISARMED;
        if (core == self) {
            selfDue = true;
        } else {
            broadcast->ops.send(broadcast->ops.context, core);
        }
    }
    // A stray interrupt finds the hardware already stopped: stopped again, a PIT could load its counter and fire anew.
    bool wasArmed = broadcast->armedNs != TIMER_DISARMED;
    broadcast->armedNs = next;
    if (next == TIMER_DISARMED) {
        if (wasArmed) {
            broadcast->ops.stop(broadcast->ops.context);
        }
    } else {
        broadcast->ops.program(broadcast->ops.context, next);
    }
    spinUnlock(&broadcast->lock);
    return selfDue;
}
