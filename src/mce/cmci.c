#define LOG_PREFIX "mce: "
#include "irq/vectors.h"
#include "mce/internal.h"

// Linux's cmci_supported: Intel's, not turned off, MCG_CAP's CMCI and the local APIC's CMCI entry.
static bool supported(const struct MceCore *core, uint64_t cap) {
    const struct MceConfig *config = core->config;
    if (config->cmciDisabled || config->ignoreCe || core->cpu.vendor != MCE_VENDOR_INTEL) {
        return false;
    }
    return core->cpu.apicMaxLvt >= MCE_APIC_LVT_CMCI_INDEX && (cap & MCG_CAP_CMCI) != 0;
}

// Linux's cmci_pick_threshold: a storm's threshold kept (the last owner left the bank storming); else 1, or with
// mce=bios_cmci_threshold firmware's, 1 where it set none (*biosZero).
static uint64_t pickThreshold(const struct MceCore *core, uint64_t value, bool *biosZero) {
    uint64_t threshold = value & MCI_CTL2_THRESHOLD;
    if (threshold == CMCI_STORM_THRESHOLD) {
        return value;
    }
    if (!core->config->biosCmciThreshold) {
        return (value & ~MCI_CTL2_THRESHOLD) | CMCI_THRESHOLD;
    }
    if (threshold == 0) {
        *biosZero = true;
        return value | CMCI_THRESHOLD;
    }
    return value;
}

// Linux's cmci_claim_bank: CMCI turned on; where it sticks the bank is this core's and leaves the poll, unless its
// last owner left it storming. Where we differ: Linux keeps the threshold it finds as the bank's own even when that is
// a storm's, which a storm's end would then put back; ours is 1 then.
static void claimBank(struct MceCore *core, unsigned bank, uint64_t value) {
    uint32_t msr = MSR_MC0_CTL2 + bank;
    writeMsr(core, msr, value | MCI_CTL2_CMCI_EN);
    if ((readMsr(core, msr) & MCI_CTL2_CMCI_EN) == 0) {
        core->storms[bank].pollOnly = true;
        return;
    }
    uint64_t bit = 1ull << bank;
    core->thresholdBanks |= bit;
    core->coveredBanks |= bit;
    uint64_t threshold = value & MCI_CTL2_THRESHOLD;
    if (core->cmciThreshold[bank] == 0) {
        core->cmciThreshold[bank] = threshold == CMCI_STORM_THRESHOLD ? CMCI_THRESHOLD : (uint16_t)threshold;
    }
    if (threshold == CMCI_STORM_THRESHOLD) {
        logWriteTo(core->log, LOG_NOTICE, LOG_PREFIX "CPU%u BANK%u CMCI inherited storm", core->cpu.cpu, bank);
        stormInherit(core, bank);
        return;
    }
    core->pollBanks &= ~bit;
}

// Linux's cmci_discover, under the lock every core shares: a bank whose CMCI is on is another core's (two cores may
// see one bank), neither claimed nor polled here.
static void discover(struct MceCore *core) {
    bool biosZero = false;
    uint64_t flags = spinLockIrqSave(&core->shared->lock);
    for (unsigned bank = 0; bank < core->bankCount; bank++) {
        if ((core->thresholdBanks >> bank & 1) != 0) {
            continue;
        }
        uint64_t value = readMsr(core, MSR_MC0_CTL2 + bank);
        if ((value & MCI_CTL2_CMCI_EN) != 0) {
            core->pollBanks &= ~(1ull << bank);
            core->coveredBanks |= 1ull << bank;
            continue;
        }
        claimBank(core, bank, pickThreshold(core, value, &biosZero));
    }
    bool say = biosZero && !core->shared->biosZeroThresholdSaid;
    core->shared->biosZeroThresholdSaid |= biosZero;
    spinUnlockIrqRestore(&core->shared->lock, flags);
    if (say) {
        logWriteTo(core->log, LOG_INFO, LOG_PREFIX "bios_cmci_threshold: Some banks do not have valid thresholds set");
        logWriteTo(core->log, LOG_INFO,
                   LOG_PREFIX "bios_cmci_threshold: Make sure your BIOS supports this boot option");
    }
}

void cmciStart(struct MceCore *core, uint64_t cap) {
    if (!supported(core, cap)) {
        return;
    }
    core->cmci = true;
    discover(core);
    // Fixed delivery, unmasked (Linux's APIC_DM_FIXED, 0).
    core->ops->apicWrite(core->context, MCE_APIC_LVT_CMCI, VECTOR_THRESHOLD);
    // Linux's cmci_recheck: what came before the interrupt could.
    mcePollBanks(core, 0, core->thresholdBanks);
}

void cmciStorm(struct MceCore *core, unsigned bank, bool on) {
    if (!core->cmci || (core->thresholdBanks >> bank & 1) == 0) {
        return;
    }
    uint64_t threshold = on ? CMCI_STORM_THRESHOLD : core->cmciThreshold[bank];
    uint32_t msr = MSR_MC0_CTL2 + bank;
    uint64_t flags = spinLockIrqSave(&core->shared->lock);
    writeMsr(core, msr, (readMsr(core, msr) & ~MCI_CTL2_THRESHOLD) | threshold);
    spinUnlockIrqRestore(&core->shared->lock, flags);
}
