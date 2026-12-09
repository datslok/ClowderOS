// Kernel glue, not built into the Windows tests: the calls run on the cores themselves.
#include "smp/kernel_call.h"

#include "arch/cpu.h"
#include "arch/interrupt_flag.h"
#include "arch/per_core.h"
#include "arch/preempt.h"
#include "irq/apic.h"
#include "irq/vectors.h"
#include "mm/slab.h"
#include "smp/call.h"
#include "smp/kernel_stop.h"

static void sendCall(uint32_t apicId) {
    apicSendIpi(apicId, VECTOR_CALL_FUNCTION);
}

static const struct SmpCallOps OPS = {.send = sendCall, .relax = cpuRelax};
static struct SmpCalls calls = {.ops = &OPS};

// Linux's sysvec_call_function: the EOI first, so a sender setting its bit after the inbox is taken has its own
// interrupt come.
static void callInterrupt(struct InterruptFrame *) {
    apicEoi();
    smpCallAnswer(&calls, thisCoreNumber());
}

void smpCallStart(void) {
    struct SmpCoresKnown cores = smpCoresKnown();
    if (cores.possible == 0) {
        return;
    }
    struct SmpCallRequest *requests = kzalloc(cores.possible * sizeof(*requests), GFP_KERNEL);
    uint64_t *words = kzalloc(smpCallWords(cores.possible) * sizeof(uint64_t), GFP_KERNEL);
    if (requests == nullptr || words == nullptr) {
        kfree(requests);
        kfree(words);
        return;
    }
    calls.online = cores.online;
    calls.apicIds = cores.apicIds;
    calls.possible = cores.possible;
    smpCallInit(&calls, requests, words);
    irqSetHandler(VECTOR_CALL_FUNCTION, callInterrupt);
}

bool smpCallCores(const uint64_t *cores, void (*run)(void *argument), void *argument) {
    if (!cpuInterruptsEnabled()) {
        return false;
    }
    // possible stays 0 without room; then only the boot core's lone run, before the others start, has nothing to ask.
    if (calls.possible == 0) {
        return smpOnlineCount() <= 1;
    }
    // Preemption off, as Linux's on_each_cpu_mask: a thread moved meanwhile would share its old core's request slot
    // with the next caller there.
    preemptDisable();
    smpCallMany(&calls, thisCoreNumber(), cores, run, argument);
    preemptEnable();
    return true;
}

bool smpCallOthers(void (*run)(void *argument), void *argument) {
    return smpCallCores(calls.online, run, argument);
}
