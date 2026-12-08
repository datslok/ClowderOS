// Kernel glue, not built into the Windows tests: the stop runs on the stopped cores themselves.
#include "smp/kernel_stop.h"

#include "arch/cpu.h"
#include "arch/interrupt_flag.h"
#include "arch/per_core.h"
#include "irq/apic.h"
#include "irq/nmi.h"
#include "irq/vectors.h"
#include "lib/bitmap.h"
#include "mm/slab.h"
#include "smp/cores.h"
#include "smp/stop.h"

static void sendStop(uint32_t apicId) {
    apicSendIpi(apicId, VECTOR_REBOOT);
}

// The clock is set by smpStopStart: time/ is smp/'s layer, so it comes from init.
static struct SmpStopOps ops = {.sendStop = sendStop, .sendNmi = apicSendNmi};
static struct SmpStop stop = {.ops = &ops, .stopping = -1};
static uint32_t *apicIds;

// Linux's stop_this_cpu: interrupts off, the APIC off, then offline and no longer waited for, halted for good; an NMI
// still wakes the halt and returns to it. Linux's mcheck_cpu_clear is left out: it hands Intel's CMCI banks back for a
// kexec'd kernel, and there is none to hand them to.
[[noreturn]] static void stopThisCore(void) {
    cpuInterruptsOff();
    apicDisable();
    smpStopMark(&stop, thisCoreNumber());
    cpuHaltForever();
}

// Linux's sysvec_reboot.
static void stopInterrupt(struct InterruptFrame *) {
    apicEoi();
    stopThisCore();
}

// Linux's smp_stop_nmi_callback, run first of the NMI handlers. Registered at boot rather than at the stop, as Linux
// does, so no handler is added while other cores read the list; it claims an NMI only while a stop is on.
static int stopNmi(enum NmiType, struct InterruptFrame *) {
    if (!smpStopWanted(&stop, thisCoreNumber())) {
        return NMI_DONE;
    }
    stopThisCore();
}

static struct NmiAction stopAction = {.handler = stopNmi, .name = "smp_stop"};

void smpStopStart(unsigned possible, uint32_t bootApicId, uint64_t (*now)(void)) {
    size_t words = bitmapWords(possible);
    uint64_t *online = kzalloc(words * sizeof(uint64_t), GFP_KERNEL);
    uint64_t *pending = kzalloc(words * sizeof(uint64_t), GFP_KERNEL);
    apicIds = kzalloc(possible * sizeof(uint32_t), GFP_KERNEL);
    if (online == nullptr || pending == nullptr || apicIds == nullptr) {
        kfree(online);
        kfree(pending);
        kfree(apicIds);
        apicIds = nullptr;
        return;
    }
    ops.now = now;
    stop.online = online;
    stop.pending = pending;
    stop.apicIds = apicIds;
    stop.noNmi = smpConfig.noNmiIpi != 0;
    apicIds[0] = bootApicId;
    bitmapSet(online, 0);
    irqSetHandler(VECTOR_REBOOT, stopInterrupt);
    nmiRegister(&nmiHandlers, NMI_LOCAL, &stopAction, true);
    // Last, with release ordering: a core reading possible non-zero finds the rest in place.
    __atomic_store_n(&stop.possible, possible, __ATOMIC_RELEASE);
}

void smpStopKnowCore(unsigned number, uint32_t apicId) {
    if (apicIds != nullptr && number < stop.possible) {
        apicIds[number] = apicId;
    }
}

void smpStopCoreOnline(unsigned number) {
    if (number < __atomic_load_n(&stop.possible, __ATOMIC_ACQUIRE)) {
        bitmapSet(stop.online, number);
    }
}

struct SmpCoresKnown smpCoresKnown(void) {
    unsigned possible = __atomic_load_n(&stop.possible, __ATOMIC_ACQUIRE);
    return (struct SmpCoresKnown){.online = stop.online, .apicIds = apicIds, .possible = possible};
}

unsigned smpOnlineCount(void) {
    unsigned possible = __atomic_load_n(&stop.possible, __ATOMIC_ACQUIRE);
    if (possible == 0) {
        return 1;
    }
    return (unsigned)bitmapCount(stop.online, possible);
}

void smpStopTestWait(uint64_t wait_ns) {
    stop.testWait_ns = wait_ns;
}

bool smpStopOtherCores(void) {
    if (__atomic_load_n(&stop.possible, __ATOMIC_ACQUIRE) == 0) {
        return false;
    }
    struct SmpStopResult result = smpStopOthers(&stop, thisCoreNumber());
    if (result.first) {
        apicDisable();
    }
    return result.byNmi;
}
