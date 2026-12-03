// A function run on other cores, waited for, as Linux's smp_call_function_many with wait (kernel/smp.c;
// docs/research/MEMORY.md, "Draining across cores"): the slab's drain asks each core to empty its own magazines, and
// TLB shootdowns will ask each to flush. Each core has one request of its own, and an inbox of a bit a sender: a
// sender sets its bit in each target's inbox and sends the call-function vector only when that inbox word was empty,
// as Linux sends only when the target's queue was; each target runs every sender's function, then clears its own bit
// in the sender's waiting bitmap. Pure: the sends and the waits come through ops, so the tests run it on threads; the
// kernel's glue is smp/kernel_call.c. Cost: nothing until a call; then one interrupt a core; 2 × possible² bits.
#pragma once

#include <stddef.h>
#include <stdint.h>

struct SmpCallOps {
    // The call-function vector to the core apicId.
    void (*send)(uint32_t apicId);
    // Between looks at the cores yet to answer: the kernel's pause. Interrupts are on, so this core's own calls come
    // in meanwhile.
    void (*relax)(void);
};

// A core's call: what each target runs, and the targets yet to run it (possible bits).
struct SmpCallRequest {
    void (*run)(void *argument);
    void *argument;
    uint64_t *waiting;
};

struct SmpCalls {
    const struct SmpCallOps *ops;
    // possible requests, one a sender; possible inboxes of bitmapWords(possible) words each, the senders whose call
    // the core has yet to run (Linux's call_single_queue).
    struct SmpCallRequest *requests;
    uint64_t *inboxes;
    // The online cores' bitmap (smp/stop.h's) and each core's APIC ID.
    const uint64_t *online;
    const uint32_t *apicIds;
    unsigned possible;
};

// The words of room smpCallInit needs for possible cores: each request's waiting bitmap and each inbox.
size_t smpCallWords(unsigned possible);

// calls over requests (possible of them) and words (smpCallWords, zeroed).
void smpCallInit(struct SmpCalls *calls, struct SmpCallRequest *requests, uint64_t *words);

// run(argument) on each core in cores that is online, but self, Linux's smp_call_function_many(wait): returns once each
// has run it or gone offline (a panic's stop). Only with interrupts on, as Linux warns: two cores calling each other
// with interrupts off would each wait for ever, as would one waiting on a core spinning on a lock it holds.
void smpCallMany(struct SmpCalls *calls, unsigned self, const uint64_t *cores, void (*run)(void *argument),
                 void *argument);

// The call-function interrupt on core, after its EOI: every waiting sender's function run, each sender told.
void smpCallAnswer(struct SmpCalls *calls, unsigned core);
