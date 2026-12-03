// What the machine-check files share inside src/mce/, not part of its interface (mce/mce.h): the registers' addresses
// and access, the clock, and the steps one file takes for another.
#pragma once

#include "mce/mce.h"

// Linux's mca_msr_reg: SMCA's banks 0x10 apart from 0xc0002000, the others 4 apart from 0x400.
static inline uint32_t bankRegister(const struct MceCore *core, unsigned bank, enum MceRegister reg) {
    if (core->cpu.smca) {
        return MSR_SMCA_MC0_CTL + 0x10 * bank + reg;
    }
    return MSR_MC0_CTL + 4 * bank + reg;
}

static inline uint64_t readMsr(const struct MceCore *core, uint32_t msr) {
    return core->ops->read(core->context, msr);
}

static inline void writeMsr(const struct MceCore *core, uint32_t msr, uint64_t value) {
    core->ops->write(core->context, msr, value);
}

static inline uint64_t now(const struct MceCore *core) {
    return core->clock_ns != nullptr ? core->clock_ns() : 0;
}

// Linux's x86_vfm >= INTEL_CORE_YONAH: Intel from family 6 model 0xe on, whose banks are clean after a reset and whose
// #MC is broadcast.
static inline bool intelFromYonah(const struct MceCpu *cpu) {
    return cpu->vendor == MCE_VENDOR_INTEL && (cpu->family > 6 || (cpu->family == 6 && cpu->model >= 0xe));
}

// Every bank's bit.
static inline uint64_t allBanks(const struct MceCore *core) {
    return core->bankCount == 64 ? ~0ull : (1ull << core->bankCount) - 1;
}

// Intel's CMCI on this core where the CPU has it (cmci.c, Linux's intel_init_cmci): banks claimed, the APIC's entry
// set, the claimed banks read once. cap is MCG_CAP.
void cmciStart(struct MceCore *core, uint64_t cap);

// Linux's mce_intel_handle_storm: a claimed bank's threshold raised for a storm, or put back.
void cmciStorm(struct MceCore *core, unsigned bank, bool on);

// AMD's threshold and deferred-error interrupts on this core (amd_threshold.c, Linux's mce_amd_feature_init).
void amdInterruptsStart(struct MceCore *core);

// Linux's amd_reset_thr_limit, as a bank is cleared: its counters set to count to 1 again, their overflow cleared.
void amdRearmBank(struct MceCore *core, unsigned bank);

// Linux's mce_amd_handle_storm: a bank's counters stop interrupting for a storm, or start again.
void amdStorm(struct MceCore *core, unsigned bank, bool on);

// Linux's mce_track_storm for the bank just read, its STATUS status (storm.c).
void stormTrack(struct MceCore *core, unsigned bank, uint64_t status);

// Linux's mce_inherit_storm and cmci_storm_begin: a bank whose last owner left it storming.
void stormInherit(struct MceCore *core, unsigned bank);

// The broadcast #MC's meeting (rendezvous.c). Linux's mce_start's order: 1 the Monarch, more a Subject; or alone (no
// rendezvous: each core decides for itself), or panic (*verdict filled).
static constexpr int MCE_ORDER_ALONE = -1;
static constexpr int MCE_ORDER_PANIC = 0;

// Linux's mce_start on core: its no_way_out added to every core's, then every online core waited for, then its turn
// to scan; *noWayOut becomes whether any core must panic.
int mceRendezvousStart(struct MceCore *core, bool *noWayOut, struct McePanic *verdict);

// Linux's mce_end once core has scanned, its worst error in core->seen: the next core's turn; the Monarch waits for
// every core, then grades them all (Linux's mce_reign). order when it may go on, MCE_ORDER_ALONE when core decides for
// itself, MCE_ORDER_PANIC with *verdict filled.
int mceRendezvousEnd(struct MceCore *core, int order, struct McePanic *verdict);

// Linux's mce_panic's verdict, false: message, the error final that decided it (found by finalCore), its reason; only
// the first core to panic panics, the others wait for its panic (Linux's mce_panicked).
bool mcePanicVerdict(struct MceCore *core, struct McePanic *verdict, const char *message, struct MceCore *finalCore,
                     const struct MceRecord *final, const char *reason);
