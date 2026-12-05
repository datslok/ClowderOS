// The hackbench stress test (sched/stress.h); its pipe's wakes follow Linux's fs/pipe.c.
#include "sched/stress.h"

#include "arch/preempt.h"

void stressInit(struct Stress *stress, unsigned groups, unsigned pairs, unsigned messages) {
    *stress = (struct Stress){
        .groups = groups < STRESS_GROUPS_MAX ? groups : STRESS_GROUPS_MAX,
        .pairs = pairs < STRESS_PAIRS_MAX ? pairs : STRESS_PAIRS_MAX,
        .messages = messages,
    };
    waitQueueInit(&stress->ended);
    unsigned worker = 0;
    for (unsigned group = 0; group < stress->groups; group++) {
        for (unsigned index = 0; index < stress->pairs; index++) {
            struct StressMailbox *box = &stress->mailboxes[group][index];
            waitQueueInit(&box->room);
            waitQueueInit(&box->data);
            for (unsigned side = 0; side < 2; side++) {
                stress->workers[worker++] =
                    (struct StressWorker){.stress = stress, .group = group, .index = index, .sender = side == 0};
            }
        }
    }
}

unsigned stressWorkerCount(const struct Stress *stress) {
    return stress->groups * stress->pairs * 2;
}

// The core running now, by its queue's number, noted as one the test ran on.
static void noteCore(struct Stress *stress) {
    preemptDisable();
    unsigned number = runQueueThisCore()->number;
    preemptEnable();
    if (number < 64) {
        __atomic_fetch_or(&stress->cores, 1ull << number, __ATOMIC_RELAXED);
    }
}

// Linux's pipe_writable, then the write under the pipe's lock: whether it was empty (its reader to wake) and still has
// room (the next writer to wake).
static bool tryPut(struct StressMailbox *box, uint64_t value, bool *wasEmpty, bool *roomLeft) {
    spinLock(&box->lock);
    bool put = box->count < STRESS_MAILBOX_SLOTS;
    if (put) {
        *wasEmpty = box->count == 0;
        box->slots[(box->head + box->count) % STRESS_MAILBOX_SLOTS] = value;
        box->count++;
        *roomLeft = box->count < STRESS_MAILBOX_SLOTS;
    }
    spinUnlock(&box->lock);
    return put;
}

// Linux's pipe_write: the reader woken only when the pipe was empty; a writer that waited and left room wakes the next
// (wake_next_writer), as its exclusive wait woke only it.
static void send(struct StressMailbox *box, uint64_t value) {
    bool wasEmpty = false;
    bool roomLeft = false;
    bool waited = false;
    if (!tryPut(box, value, &wasEmpty, &roomLeft)) {
        waited = true;
        waitEventExclusive(&box->room, tryPut(box, value, &wasEmpty, &roomLeft));
    }
    if (wasEmpty) {
        wakeUp(&box->data);
    }
    if (waited && roomLeft) {
        wakeUp(&box->room);
    }
}

// Linux's pipe_readable, then the read: whether the pipe was full (a writer to wake).
static bool tryTake(struct StressMailbox *box, uint64_t *value, bool *wasFull) {
    spinLock(&box->lock);
    bool taken = box->count != 0;
    if (taken) {
        *wasFull = box->count == STRESS_MAILBOX_SLOTS;
        *value = box->slots[box->head];
        box->head = (box->head + 1) % STRESS_MAILBOX_SLOTS;
        box->count--;
    }
    spinUnlock(&box->lock);
    return taken;
}

// Linux's pipe_read: a writer woken only when the pipe was full.
static uint64_t receive(struct StressMailbox *box) {
    uint64_t value = 0;
    bool wasFull = false;
    waitEvent(&box->data, tryTake(box, &value, &wasFull));
    if (wasFull) {
        wakeUp(&box->room);
    }
    return value;
}

// hackbench's sender: each message in turn to every receiver of its group.
static void sendAll(struct Stress *stress, unsigned group, unsigned sender) {
    for (unsigned sequence = 0; sequence < stress->messages; sequence++) {
        for (unsigned receiver = 0; receiver < stress->pairs; receiver++) {
            send(&stress->mailboxes[group][receiver], stressMessage(sender, sequence));
        }
        noteCore(stress);
    }
}

// Each sender's messages expected in its order.
static void receiveAll(struct Stress *stress, unsigned group, unsigned receiver) {
    struct StressReceived *received = &stress->received[group][receiver];
    unsigned total = stress->pairs * stress->messages;
    for (unsigned count = 0; count < total; count++) {
        uint64_t value = receive(&stress->mailboxes[group][receiver]);
        unsigned sender = (unsigned)(value >> 32);
        unsigned sequence = (unsigned)value;
        if (sender >= stress->pairs || sequence != received->next[sender]) {
            received->outOfOrder = true;
        } else {
            received->next[sender]++;
        }
        received->count++;
        noteCore(stress);
    }
}

void stressWork(void *argument) {
    struct StressWorker *worker = argument;
    if (worker->sender) {
        sendAll(worker->stress, worker->group, worker->index);
    } else {
        receiveAll(worker->stress, worker->group, worker->index);
    }
    __atomic_add_fetch(&worker->stress->done, 1, __ATOMIC_RELEASE);
    wakeUpAll(&worker->stress->ended);
}

bool stressDone(const struct Stress *stress) {
    return __atomic_load_n(&stress->done, __ATOMIC_ACQUIRE) == stressWorkerCount(stress);
}

static bool receivedRight(const struct Stress *stress, const struct StressReceived *received) {
    if (received->outOfOrder || received->count != stress->pairs * stress->messages) {
        return false;
    }
    for (unsigned sender = 0; sender < stress->pairs; sender++) {
        if (received->next[sender] != stress->messages) {
            return false;
        }
    }
    return true;
}

unsigned stressWrong(const struct Stress *stress) {
    unsigned wrong = 0;
    for (unsigned group = 0; group < stress->groups; group++) {
        for (unsigned receiver = 0; receiver < stress->pairs; receiver++) {
            wrong += !receivedRight(stress, &stress->received[group][receiver]);
        }
    }
    return wrong;
}
