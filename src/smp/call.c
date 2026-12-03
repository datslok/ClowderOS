#include "smp/call.h"

#include "lib/bitmap.h"

size_t smpCallWords(unsigned possible) {
    return 2 * (size_t)possible * bitmapWords(possible);
}

void smpCallInit(struct SmpCalls *calls, struct SmpCallRequest *requests, uint64_t *words) {
    size_t perCore = bitmapWords(calls->possible);
    calls->requests = requests;
    calls->inboxes = words;
    for (unsigned core = 0; core < calls->possible; core++) {
        requests[core] = (struct SmpCallRequest){.waiting = words + ((size_t)calls->possible + core) * perCore};
    }
}

static uint64_t *inboxOf(const struct SmpCalls *calls, unsigned core) {
    return calls->inboxes + (size_t)core * bitmapWords(calls->possible);
}

// Whether a core yet to answer is still online.
static bool anyWaiting(const struct SmpCalls *calls, const struct SmpCallRequest *request) {
    for (size_t word = 0; word < bitmapWords(calls->possible); word++) {
        uint64_t waiting = __atomic_load_n(&request->waiting[word], __ATOMIC_ACQUIRE);
        if ((waiting & __atomic_load_n(&calls->online[word], __ATOMIC_ACQUIRE)) != 0) {
            return true;
        }
    }
    return false;
}

// The request is written before any inbox bit, and the bit set with release ordering, so a target that finds the bit
// finds the request whole. A target walking its inbox may run the call before its send; the send then wakes an
// interrupt with nothing to run, which costs only the interrupt.
void smpCallMany(struct SmpCalls *calls, unsigned self, const uint64_t *cores, void (*run)(void *argument),
                 void *argument) {
    struct SmpCallRequest *request = &calls->requests[self];
    request->run = run;
    request->argument = argument;
    for (size_t word = 0; word < bitmapWords(calls->possible); word++) {
        uint64_t targets =
            __atomic_load_n(&cores[word], __ATOMIC_RELAXED) & __atomic_load_n(&calls->online[word], __ATOMIC_ACQUIRE);
        __atomic_store_n(&request->waiting[word], targets, __ATOMIC_RELAXED);
    }
    bitmapClear(request->waiting, self);
    uint64_t bit = 1ull << self % BITMAP_WORD_BITS;
    BITMAP_FOR_EACH(core, request->waiting, calls->possible) {
        uint64_t *word = &inboxOf(calls, (unsigned)core)[self / BITMAP_WORD_BITS];
        if (__atomic_fetch_or(word, bit, __ATOMIC_RELEASE) == 0) {
            calls->ops->send(calls->apicIds[core]);
        }
    }
    while (anyWaiting(calls, request)) {
        calls->ops->relax();
    }
}

// Each inbox word taken whole: a sender setting a bit after the take finds the word empty and sends again.
void smpCallAnswer(struct SmpCalls *calls, unsigned core) {
    uint64_t *inbox = inboxOf(calls, core);
    for (size_t word = 0; word < bitmapWords(calls->possible); word++) {
        uint64_t senders = __atomic_exchange_n(&inbox[word], 0, __ATOMIC_ACQUIRE);
        while (senders != 0) {
            unsigned sender = (unsigned)(word * BITMAP_WORD_BITS) + (unsigned)__builtin_ctzll(senders);
            senders &= senders - 1;
            struct SmpCallRequest *request = &calls->requests[sender];
            request->run(request->argument);
            bitmapClear(request->waiting, core);
        }
    }
}
