#include "sched/kernel_wishes.h"

#include "arch/cpu.h"
#include "arch/per_core.h"
#include "arch/safe_return.h"
#include "arch/sections.h"
#include "arch/syscall.h"
#include "lib/bitmap.h"
#include "log/panic.h"
#include "mm/slab.h"

RO_AFTER_INIT uint64_t wishesLsCfgBase;

// One a core, the first of its threads' used; nullptr where the switch is each thread's own. Set once the cores are up,
// after RO_AFTER_INIT data is sealed.
static struct SharedStoreBypass *shared;
static const struct SchedTopology *topologyKnown;
static unsigned coresPossible;
// What this core last asked of the switch outside IA32_SPEC_CTRL.
PER_CORE static bool storeBypassOff;

void wishesWriteStoreBypass(bool off) {
    if (speculationDefences.storeBypassWay == STORE_BYPASS_BY_VIRT_SPEC_CTRL) {
        cpuWriteMsr(MSR_VIRT_SPEC_CTRL, off ? SPEC_CTRL_SSBD : 0);
    } else if (speculationDefences.storeBypassWay == STORE_BYPASS_BY_LS_CFG) {
        cpuWriteMsr(MSR_LS_CFG, wishesLsCfgBase | (off ? 1ull << speculationDefences.lsCfgBit : 0));
    }
}

void wishesStartCores(const struct SchedTopology *topology, unsigned possible) {
    if (speculationDefences.storeBypassWay != STORE_BYPASS_BY_LS_CFG || !speculationDefences.lsCfgShared) {
        return;
    }
    topologyKnown = topology;
    coresPossible = possible;
    shared = kzalloc(possible * sizeof(*shared), GFP_KERNEL);
    if (shared == nullptr) {
        panic("sched: no memory for %u cores' store bypass switches", possible);
    }
}

static void applyStoreBypass(bool off) {
    if (off == THIS_CORE(storeBypassOff)) {
        return;
    }
    THIS_CORE(storeBypassOff) = off;
    if (shared == nullptr) {
        wishesWriteStoreBypass(off);
        return;
    }
    size_t first = bitmapNext(topologyKnown->siblings[thisCoreNumber()], coresPossible, 0);
    sharedStoreBypassSet(&shared[first], off, wishesWriteStoreBypass);
}

// Linux's __speculation_ctrl_update. With IBRS at entry the way out to user mode writes the register anyway.
void wishesApply(const struct SpeculationWishes *wishes) {
    uint64_t now = ibrsCoreValue();
    uint64_t value = wishesRegister(&speculationDefences, wishes, now);
    if (value != now) {
        ibrsSetCoreValue(value);
        if (!speculationDefences.ibrsAtEntry) {
            cpuWriteMsr(ibrsRegister, value);
        }
    }
    if (speculationDefences.storeBypassWay > STORE_BYPASS_BY_SPEC_CTRL) {
        applyStoreBypass(wishes->noStoreBypass);
    }
}

void wishesDropGuesses(void) {
    archDropGuesses(speculationDefences.predictorCommand);
}
