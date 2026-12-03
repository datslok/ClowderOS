// AMD's corrected-error interrupts, as Linux's mce/amd.c and apic.c's extended LVT: each bank's counters in its MISC
// registers interrupt on vector 0xf9 when they overflow, SMCA's deferred errors on 0xf4, each through an extended LVT
// entry firmware picks. Where we differ: the counters count to 1, not Linux's 4095, so every error is reported at once
// and a bank whose counter interrupts needs no poll (the counter counts every error the bank logs: AMD's BKDGs and
// OSRR); storms (storm.c) bound the cost. Before Zen only MISC0's counter is used: the next blocks' addresses come
// from firmware and need an MSR read that may fault (Linux's rdmsr_safe), the exception table's step.
#define LOG_PREFIX "mce: "
#include "irq/vectors.h"
#include "lib/errno.h"
#include "mce/internal.h"

// Linux's FW_BUG prefix (include/linux/printk.h).
#define FW_BUG "[Firmware Bug]: "

// Linux's eilvt_entry_is_changeable: masked entries are free; a masked one may always be written; else the same.
static bool changeable(uint32_t old, uint32_t entry) {
    return (old & MCE_APIC_LVT_MASKED) != 0 || entry == MCE_APIC_LVT_MASKED || (entry & ~MCE_APIC_LVT_MASKED) == old;
}

// Linux's reserve_eilvt_offset: what entry offset carries on every core, so all agree; what it holds after.
static uint32_t reserveEilvt(struct MceCore *core, unsigned offset, uint32_t entry) {
    if (offset >= MCE_EILVT_COUNT) {
        return ~0u;
    }
    uint64_t flags = spinLockIrqSave(&core->shared->lock);
    uint32_t held = core->shared->eilvt[offset] & ~MCE_APIC_LVT_MASKED;
    if (held != 0 && !changeable(held, entry)) {
        spinUnlockIrqRestore(&core->shared->lock, flags);
        return held;
    }
    core->shared->eilvt[offset] = entry;
    spinUnlockIrqRestore(&core->shared->lock, flags);
    if ((entry & ~MCE_APIC_LVT_MASKED) != held) {
        logWriteTo(core->log, LOG_INFO, "LVT offset %u assigned for vector 0x%02x", offset, entry);
    }
    return entry;
}

// Linux's line for an entry already in use, held for vector on whose cpu ("another" or "this").
static void sayInUse(const struct MceCore *core, uint32_t reg, unsigned offset, uint32_t entry, uint32_t held,
                     const char *whose) {
    // clang-format off: it would cut Linux's line into pieces.
    logWriteTo(core->log, LOG_ERR,
               FW_BUG "cpu %u, try to use APIC%X (LVT offset %u) for vector 0x%x, but the register is already in use "
               "for vector 0x%x on %s cpu",
               core->cpu.cpu, reg, offset, entry, held, whose);
    // clang-format on
}

// Linux's setup_APIC_eilvt: the extended LVT entry offset set to vector, fixed delivery, unmasked; 0, or -EINVAL when
// another core's entry there carries another vector, -EBUSY when this core's does.
static int setUpEilvt(struct MceCore *core, unsigned offset, uint8_t vector) {
    uint32_t reg = MCE_APIC_EILVT0 + 0x10 * offset;
    uint32_t entry = vector;
    uint32_t reserved = reserveEilvt(core, offset, entry);
    if (reserved != entry) {
        sayInUse(core, reg, offset, entry, reserved, "another");
        return -EINVAL;
    }
    uint32_t old = core->ops->apicRead(core->context, reg);
    if (!changeable(old, entry)) {
        sayInUse(core, reg, offset, entry, old, "this");
        return -EBUSY;
    }
    core->ops->apicWrite(core->context, reg, entry);
    return 0;
}

// Linux's smca_enable_interrupt_vectors, with SUCCOR: the entries firmware named in MCA_INTR_CFG set up.
static void enableSmcaVectors(struct MceCore *core) {
    uint64_t config = readMsr(core, MSR_CU_DEF_ERR);
    core->amdThresholdInterrupt = setUpEilvt(core, config >> 12 & 0xf, VECTOR_THRESHOLD) == 0;
    core->amdDeferredInterrupt = setUpEilvt(core, config >> 4 & 0xf, VECTOR_DEFERRED_ERROR) == 0;
}

// Linux's smca_configure, its interrupt half: deferred errors to the APIC where the bank can and firmware has not
// taken them; the threshold interrupt on where the bank has one.
static void configureSmca(struct MceCore *core, unsigned bank) {
    uint32_t msr = bankRegister(core, bank, MCE_CONFIG);
    uint64_t config = readMsr(core, msr);
    uint64_t bit = 1ull << bank;
    if ((config & MCA_CONFIG_DEFERRED_INT_SUPPORTED) != 0 && (config & MCA_CONFIG_DEFERRED_INT_TYPE) == 0 &&
        core->amdDeferredInterrupt) {
        core->deferredBanks |= bit;
        config |= MCA_CONFIG_DEFERRED_INT_APIC;
    }
    if ((config & MCA_CONFIG_INT_PRESENT) != 0 && core->amdThresholdInterrupt) {
        core->thresholdBanks |= bit;
        config |= MCA_CONFIG_INT_EN;
    }
    writeMsr(core, msr, config);
}

// SMCA's IF bank (instruction fetch), by IPID's hardware ID and MCA type (Linux's smca_hwid_mcatypes).
static bool smcaFetchBank(const struct MceCore *core, unsigned bank) {
    uint64_t ipid = readMsr(core, bankRegister(core, bank, MCE_IPID));
    return (ipid >> 32 & 0xfff) == 0xb0 && (ipid >> 48 & 0xffff) == 1;
}

// Linux's disable_err_thresholding: counters whose interrupts are wrong turned off (CNTP cleared), with HWCR's
// McStatusWrEn on meanwhile: family 0x15's bank 4, family 0x17 models 0x10-0x2f's IF bank (erratum 1114).
static void disableBadCounters(struct MceCore *core, unsigned bank) {
    uint32_t msrs[2];
    unsigned count = 0;
    if (core->cpu.family == 0x15 && bank == 4) {
        msrs[count++] = 0x413;
        msrs[count++] = 0xc0000408;
    } else if (core->cpu.family == 0x17 && core->cpu.model >= 0x10 && core->cpu.model <= 0x2f && core->cpu.smca &&
               smcaFetchBank(core, bank)) {
        msrs[count++] = bankRegister(core, bank, MCE_MISC);
    }
    if (count == 0) {
        return;
    }
    uint64_t hwcr = readMsr(core, MSR_K7_HWCR);
    bool toggle = (hwcr & HWCR_MC_STATUS_WR_EN) == 0;
    if (toggle) {
        writeMsr(core, MSR_K7_HWCR, hwcr | HWCR_MC_STATUS_WR_EN);
    }
    for (unsigned index = 0; index < count; index++) {
        uint64_t misc = readMsr(core, msrs[index]);
        if ((misc & MCI_MISC_CNTP) != 0) {
            writeMsr(core, msrs[index], misc & ~MCI_MISC_CNTP);
        }
    }
    if (toggle) {
        writeMsr(core, MSR_K7_HWCR, hwcr);
    }
}

// A block's register: MISC0, then SMCA's MISC1-4.
static uint32_t blockRegister(const struct MceCore *core, unsigned bank, unsigned block) {
    return block == 0 ? bankRegister(core, bank, MCE_MISC) : bankRegister(core, bank, MCE_MISC1) + block - 1;
}

// Linux's get_block_address: block 0, then SMCA's next ones while the last read's pointer is not 0; 0 for none.
static uint32_t blockAddress(const struct MceCore *core, unsigned bank, unsigned block, uint64_t last) {
    if (block > 0 && (!core->cpu.smca || (last & MCI_MISC_BLKPTR) == 0)) {
        return 0;
    }
    return blockRegister(core, bank, block);
}

// Linux's lvt_interrupt_supported: the block says it can interrupt; before Zen, bank 4 (the northbridge's) always can.
static bool canInterrupt(const struct MceCore *core, unsigned bank, uint64_t misc) {
    return (!core->cpu.smca && bank == 4) || (misc & MCI_MISC_INTP) != 0;
}

// Linux's lvt_off_valid, before Zen: the entry this core set up is the one the block names.
static bool lvtOffsetValid(const struct MceCore *core, unsigned bank, unsigned block, int offset, uint32_t address,
                           uint64_t misc) {
    unsigned named = (unsigned)((misc & MCI_MISC_LVT_OFFSET) >> 52);
    if (offset < 0) {
        logWriteTo(core->log, LOG_ERR,
                   FW_BUG "cpu %u, failed to setup threshold interrupt for bank %u, block %u (MSR%08X=0x%x%08x)",
                   core->cpu.cpu, bank, block, address, (uint32_t)(misc >> 32), (uint32_t)misc);
        return false;
    }
    if ((unsigned)offset != named) {
        logWriteTo(core->log, LOG_ERR,
                   FW_BUG "cpu %u, invalid threshold interrupt offset %d for bank %u, block %u (MSR%08X=0x%x%08x)",
                   core->cpu.cpu, offset, bank, block, address, (uint32_t)(misc >> 32), (uint32_t)misc);
        return false;
    }
    return true;
}

// Linux's threshold_restart_block: when reset, the counter set to overflow at the threshold's error (AMD's BKDGs: it
// overflows on the step from 0xffe to 0xfff); the extended LVT entry named when lvtOffset is one; the interrupt to the
// APIC when wanted; counting on.
static void restartBlock(struct MceCore *core, uint32_t address, bool reset, bool interrupt, int lvtOffset) {
    uint64_t misc = readMsr(core, address);
    if (reset) {
        misc = (misc & ~(MCI_MISC_ERR_COUNT | MCI_MISC_OVERFLOW)) | (MCE_THRESHOLD_MAX - MCE_AMD_THRESHOLD) << 32;
    }
    if (lvtOffset >= 0) {
        misc = (misc & ~MCI_MISC_LVT_OFFSET) | (uint64_t)lvtOffset << 52;
    }
    misc &= ~MCI_MISC_INT_TYPE;
    if (interrupt) {
        misc |= MCI_MISC_INT_APIC;
    }
    writeMsr(core, address, misc | MCI_MISC_COUNT_EN);
}

// Each of bank's blocks set up restarted, interrupting where it can when interrupt says so.
static void restartBank(struct MceCore *core, unsigned bank, bool reset, bool interrupt) {
    for (unsigned block = 0; block < MCE_THRESHOLD_BLOCKS; block++) {
        if ((core->amdBlocks[bank] >> block & 1) != 0) {
            restartBlock(core, blockRegister(core, bank, block), reset,
                         interrupt && (core->amdInterruptBlocks[bank] >> block & 1) != 0, -1);
        }
    }
}

// Linux's prepare_threshold_block and mce_threshold_block_init: the block's counter set to 1 and its interrupt on.
// Before Zen the entry is the block's own, set up by the first block that names one (*offset). A bank whose MISC0
// interrupts is covered: off the poll.
static void prepareBlock(struct MceCore *core, unsigned bank, unsigned block, uint32_t address, uint64_t misc,
                         int *offset) {
    bool capable = canInterrupt(core, bank, misc);
    bool deliverable = capable && core->cpu.smca && core->amdThresholdInterrupt;
    if (capable) {
        core->thresholdBanks |= 1ull << bank;
        core->amdInterruptBlocks[bank] |= 1u << block;
    }
    core->amdBlocks[bank] |= 1u << block;
    int lvtOffset = -1;
    if (!core->cpu.smca) {
        int named = (int)((misc & MCI_MISC_LVT_OFFSET) >> 52);
        if (*offset < 0 && setUpEilvt(core, (unsigned)named, VECTOR_THRESHOLD) == 0) {
            *offset = named;
        }
        core->amdThresholdInterrupt |= *offset == named;
        if (capable && lvtOffsetValid(core, bank, block, *offset, address, misc)) {
            lvtOffset = *offset;
            deliverable = true;
        }
    }
    restartBlock(core, address, true, capable, lvtOffset);
    if (block == 0 && deliverable) {
        core->coveredBanks |= 1ull << bank;
        core->pollBanks &= ~(1ull << bank);
    }
}

// Linux's mce_amd_feature_init's walk of a bank's blocks: those there, counting and not firmware's, set up.
static void prepareBank(struct MceCore *core, unsigned bank, int *offset) {
    uint64_t misc = 0;
    for (unsigned block = 0; block < MCE_THRESHOLD_BLOCKS; block++) {
        uint32_t address = blockAddress(core, bank, block, misc);
        if (address == 0) {
            return;
        }
        misc = readMsr(core, address);
        if ((misc & MCI_MISC_VALID) == 0 || (misc & MCI_MISC_CNTP) == 0 || (misc & MCI_MISC_LOCKED) != 0) {
            continue;
        }
        prepareBlock(core, bank, block, address, misc, offset);
    }
}

void amdInterruptsStart(struct MceCore *core) {
    if (core->cpu.vendor != MCE_VENDOR_AMD) {
        return;
    }
    if (core->cpu.smca && core->cpu.succor) {
        enableSmcaVectors(core);
    }
    int offset = -1;
    for (unsigned bank = 0; bank < core->bankCount; bank++) {
        if (core->cpu.smca) {
            configureSmca(core, bank);
            if (!core->amdThresholdInterrupt) {
                continue;
            }
        }
        disableBadCounters(core, bank);
        prepareBank(core, bank, &offset);
    }
}

void amdRearmBank(struct MceCore *core, unsigned bank) {
    restartBank(core, bank, true, !core->storms[bank].inStorm);
}

void amdStorm(struct MceCore *core, unsigned bank, bool on) {
    restartBank(core, bank, !on, !on);
}
