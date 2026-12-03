#include "mce/internal.h"

// Linux's mce_is_correctable: not uncorrected, and on AMD not deferred.
static bool correctable(const struct MceCore *core, uint64_t status) {
    if (core->cpu.vendor == MCE_VENDOR_AMD && (status & MCI_STATUS_DEFERRED) != 0) {
        return false;
    }
    return (status & MCI_STATUS_UC) == 0;
}

// Linux's mce_handle_storm: the vendor's interrupt quietened for a storm, or back.
static void handleStorm(struct MceCore *core, unsigned bank, bool on) {
    if (core->cpu.vendor == MCE_VENDOR_INTEL) {
        cmciStorm(core, bank, on);
    } else if (core->cpu.vendor == MCE_VENDOR_AMD) {
        amdStorm(core, bank, on);
    }
}

// Linux's cmci_storm_begin: the bank polled, each second while any bank storms.
static void begin(struct MceCore *core, unsigned bank) {
    core->pollBanks |= 1ull << bank;
    core->storms[bank].inStorm = true;
    core->stormyBanks++;
}

// Linux's cmci_storm_end: the bank back to its interrupt, unpolled if that covers it (Linux leaves AMD's polled, as it
// polls every AMD bank); with no bank storming, the interval back to the longest.
static void end(struct MceCore *core, unsigned bank) {
    if ((core->coveredBanks >> bank & 1) != 0) {
        core->pollBanks &= ~(1ull << bank);
    }
    core->storms[bank].history = 0;
    core->storms[bank].inStorm = false;
    if (--core->stormyBanks == 0) {
        core->interval_ns = (uint64_t)core->config->checkInterval_s * 1'000'000'000;
    }
}

// The bank's history moved on a bit a second since it was last read (one bit in a storm, when it is read each
// second): a long gap clears it.
void stormTrack(struct MceCore *core, unsigned bank, uint64_t status) {
    struct MceStormBank *storm = &core->storms[bank];
    if (storm->pollOnly) {
        return;
    }
    uint64_t time_ns = now(core);
    uint64_t shift = storm->inStorm ? 1 : (time_ns - storm->timestamp_ns + MCE_STORM_POLL_NS) / MCE_STORM_POLL_NS;
    uint64_t history = shift < 64 ? storm->history << shift : 0;
    storm->timestamp_ns = time_ns;
    if ((status & MCI_STATUS_VAL) != 0 && correctable(core, status)) {
        history |= 1;
    }
    storm->history = history;
    // Linux's printk_deferred: no "mce: " before these.
    if (storm->inStorm) {
        if ((history & ((1ull << MCE_STORM_END_POLLS) - 1)) != 0) {
            return;
        }
        logWriteTo(core->log, LOG_NOTICE, "CPU%u BANK%u CMCI storm subsided", core->cpu.cpu, bank);
        handleStorm(core, bank, false);
        end(core, bank);
        return;
    }
    if ((unsigned)__builtin_popcountll(history) < MCE_STORM_BEGIN) {
        return;
    }
    logWriteTo(core->log, LOG_NOTICE, "CPU%u BANK%u CMCI storm detected", core->cpu.cpu, bank);
    handleStorm(core, bank, true);
    begin(core, bank);
}

void stormInherit(struct MceCore *core, unsigned bank) {
    core->storms[bank].history = ~0ull;
    core->storms[bank].timestamp_ns = now(core);
    begin(core, bank);
}
