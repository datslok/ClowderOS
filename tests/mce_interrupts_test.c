// Corrected errors by interrupt (mce/mce.h) on fake MSRs and APICs: Intel's CMCI as Linux's mce/intel.c claims its
// banks, Linux's storms (mce/threshold.c), AMD's threshold and deferred interrupts (mce/amd.c, apic.c's EILVT).
#include "mce_helpers.h"
#include "test.h"

static constexpr uint64_t CAP_CMCI_10_BANKS = 10 | 1ull << 8 | 1ull << 10 | 1ull << 24;
static constexpr uint64_t SECOND = 1'000'000'000;

static uint32_t ctl2(unsigned bank) {
    return 0x280 + bank;
}

// Skylake with its local APIC's seven LVT entries, CMCI the seventh.
static struct MceCpu intel(void) {
    struct MceCpu cpu = SKYLAKE;
    cpu.apicMaxLvt = 6;
    return cpu;
}

// A core started, then its interrupts, as the kernel does once its APIC runs.
static bool start(struct MceCore *started) {
    if (!mceStartCore(started)) {
        return false;
    }
    mceStartInterrupts(started);
    return true;
}

// --- Intel's CMCI ---

// Linux's cmci_discover: each bank's CTL2 gets CMCI on and the threshold 1, and leaves the poll; the APIC's CMCI
// entry takes 0xf9, unmasked (intel_init_cmci). Every bank interrupts, so the timer never runs (ours).
TEST(cmciClaimsEveryBank) {
    reset("", intel(), CAP_CMCI_10_BANKS);
    for (unsigned bank = 0; bank < 10; bank++) {
        *slot(ctl2(bank)) = 5;
    }
    REQUIRE(start(&core));
    for (unsigned bank = 0; bank < 10; bank++) {
        CHECK_EQUAL(*slot(ctl2(bank)), 1ull << 30 | 1);
    }
    CHECK_EQUAL(core.thresholdBanks, 0x3ffull);
    CHECK_EQUAL(core.pollBanks, 0ull);
    CHECK_EQUAL(apicRegisters[0][0x2f], 0xf9u);
    CHECK_EQUAL(mcePollDelay(&core), 0ull);
    CHECK(logged("] mce: CPU 0: 10 banks, 10 by interrupt\n"));
}

// A bank another core claimed first (CMCI already on) is its: this core neither claims nor polls it, as Linux's
// cmci_skip_bank.
TEST(cmciLeavesAnotherCoresBank) {
    reset("", intel(), CAP_CMCI_10_BANKS);
    *slot(ctl2(4)) = 1ull << 30 | 1;
    REQUIRE(start(&core));
    CHECK_EQUAL(core.thresholdBanks, 0x3efull);
    CHECK_EQUAL(core.pollBanks, 0ull);
    struct MceCore second = secondCore(intel());
    REQUIRE(start(&second));
    CHECK_EQUAL(second.thresholdBanks, 0ull);
    CHECK_EQUAL(second.pollBanks, 0ull);
    CHECK_EQUAL(apicRegisters[1][0x2f], 0xf9u);
}

// CMCI that does not stick (Linux's cmci_claim_bank): the bank is polled, as before, and never storms.
TEST(cmciBankWithoutItIsPolled) {
    reset("", intel(), CAP_CMCI_10_BANKS);
    readOnly = ctl2(3);
    REQUIRE(start(&core));
    CHECK_EQUAL(core.thresholdBanks, 0x3f7ull);
    CHECK_EQUAL(core.pollBanks, 1ull << 3);
    CHECK(core.storms[3].pollOnly);
    CHECK_EQUAL(mcePollDelay(&core), 300 * SECOND);
    CHECK(logged("] mce: CPU 0: 10 banks, 9 by interrupt, 1 polled every 300 s\n"));
}

// Linux's cmci_pick_threshold: firmware's threshold kept with mce=bios_cmci_threshold, 1 where it set none, said
// once; without it, always 1.
TEST(cmciKeepsFirmwaresThresholdWhenAsked) {
    reset("mce=bios_cmci_threshold", intel(), CAP_CMCI_10_BANKS);
    *slot(ctl2(0)) = 7;
    REQUIRE(start(&core));
    CHECK_EQUAL(*slot(ctl2(0)), 1ull << 30 | 7);
    CHECK_EQUAL(*slot(ctl2(1)), 1ull << 30 | 1);
    CHECK_EQUAL(core.cmciThreshold[0], 7u);
    CHECK_EQUAL(timesLogged("] mce: bios_cmci_threshold: Some banks do not have valid thresholds set\n"), 1u);
    CHECK_EQUAL(timesLogged("] mce: bios_cmci_threshold: Make sure your BIOS supports this boot option\n"), 1u);
    for (unsigned bank = 0; bank < 10; bank++) {
        *slot(ctl2(bank)) = 0;
    }
    struct MceCore second = secondCore(intel());
    start(&second);
    CHECK_EQUAL(timesLogged("bios_cmci_threshold: Some banks"), 1u);
}

// Linux's cmci_supported: not with mce=no_cmci or mce=ignore_ce, not without MCG_CAP's CMCI, not off Intel, not
// without the APIC's CMCI entry. Then no CTL2 is touched and every bank is polled.
TEST(cmciIsOnlyWhereItCanBe) {
    struct MceCpu fewLvts = intel();
    fewLvts.apicMaxLvt = 5;
    struct MceCpu amd = QEMU64;
    amd.apicMaxLvt = 6;
    const struct {
        const char *settings;
        struct MceCpu cpu;
        uint64_t cap;
    } cases[] = {
        {"mce=no_cmci", intel(), CAP_CMCI_10_BANKS},
        {"mce=ignore_ce", intel(), CAP_CMCI_10_BANKS},
        {"", intel(), CAP_10_BANKS},
        {"", fewLvts, CAP_CMCI_10_BANKS},
        {"", amd, CAP_CMCI_10_BANKS},
    };
    for (size_t index = 0; index < sizeof(cases) / sizeof(cases[0]); index++) {
        reset(cases[index].settings, cases[index].cpu, cases[index].cap);
        REQUIRE(start(&core));
        CHECK_EQUAL(writeIndex(ctl2(0)), -1);
        CHECK_EQUAL(apicWrites, 0u);
        CHECK_EQUAL(core.pollBanks, 0x3ffull);
        CHECK_EQUAL(core.thresholdBanks, 0ull);
    }
}

// Linux's intel_threshold_interrupt: the core's own banks read, the TSC in the record; a polled bank left for the
// timer.
TEST(cmciInterruptReadsItsOwnBanks) {
    reset("", intel(), CAP_CMCI_10_BANKS);
    readOnly = ctl2(3);
    REQUIRE(start(&core));
    seen = (struct Collected){};
    fakeTsc = 0x1234;
    *slot(legacy(2, 1)) = CORRECTED;
    *slot(legacy(3, 1)) = CORRECTED;
    CHECK_EQUAL(mceThresholdInterrupt(&core), 1u);
    CHECK(logged("] mce: [Hardware Error]: CPU 0: Machine Check: 0 Bank 2: 9000000000000000\n"));
    CHECK(logged("] mce: [Hardware Error]: TSC 1234 \n"));
    CHECK_EQUAL(*slot(legacy(3, 1)), CORRECTED);
    CHECK_EQUAL(mcePoll(&core, 0), 1u);
    CHECK_EQUAL(*slot(legacy(3, 1)), 0ull);
}

// Linux's cmci_recheck: an error that came between the bootlog and CMCI, which could not interrupt for it, is logged
// once CMCI is on, with its "events logged" line (the bootlog's go without).
TEST(cmciRechecksItsBanks) {
    reset("", intel(), CAP_CMCI_10_BANKS);
    *slot(legacy(1, 1)) = CORRECTED;
    REQUIRE(mceStartCore(&core));
    CHECK(logged("Bank 1: 9000000000000000\n"));
    CHECK_EQUAL(timesLogged("Machine check events logged"), 0u);
    *slot(legacy(2, 1)) = CORRECTED;
    mceStartInterrupts(&core);
    CHECK_EQUAL(timesLogged("Machine check events logged"), 1u);
    CHECK(logged("Bank 2: 9000000000000000\n"));
    CHECK_EQUAL(core.logged, 2u);
}

// --- Storms ---

// An error in bank at the second seconds, read by the interrupt.
static void interruptAt(unsigned bank, uint64_t seconds) {
    now_ns = seconds * SECOND;
    *slot(legacy(bank, 1)) = CORRECTED;
    mceThresholdInterrupt(&core);
}

// Linux's mce_track_storm: five errors in the last 64 seconds are a storm: the bank's threshold raised to 32749
// (mce_intel_handle_storm), the bank polled each second (cmci_storm_begin). Linux's printk_deferred: no "mce: ".
TEST(stormBeginsAfterFiveErrorsInAMinute) {
    reset("", intel(), CAP_CMCI_10_BANKS);
    REQUIRE(start(&core));
    for (uint64_t second = 10; second < 14; second++) {
        interruptAt(2, second);
    }
    CHECK_EQUAL(core.stormyBanks, 0u);
    CHECK_EQUAL(mcePollDelay(&core), 0ull);
    interruptAt(2, 14);
    CHECK(logged("] CPU0 BANK2 CMCI storm detected\n"));
    CHECK_EQUAL(*slot(ctl2(2)), 1ull << 30 | 32749);
    CHECK_EQUAL(*slot(ctl2(1)), 1ull << 30 | 1);
    CHECK_EQUAL(core.pollBanks, 1ull << 2);
    CHECK_EQUAL(mcePollDelay(&core), SECOND);
}

// Linux's shift is the seconds since the last read plus one: errors 15 s apart move 16 bits each, so the fifth comes
// as the first leaves the 64-bit history: no storm. One sooner after is.
TEST(stormNeedsTheErrorsWithinAMinute) {
    reset("", intel(), CAP_CMCI_10_BANKS);
    REQUIRE(start(&core));
    for (uint64_t second = 0; second <= 60; second += 15) {
        interruptAt(2, second);
    }
    CHECK_EQUAL(core.stormyBanks, 0u);
    interruptAt(2, 70);
    CHECK_EQUAL(core.stormyBanks, 1u);
}

// A read 64 s or more after the last clears the history: four errors, a long quiet, a fifth is no storm.
TEST(stormForgetsAfterALongQuiet) {
    reset("", intel(), CAP_CMCI_10_BANKS);
    REQUIRE(start(&core));
    for (uint64_t second = 100; second < 104; second++) {
        interruptAt(2, second);
    }
    interruptAt(2, 203);
    CHECK_EQUAL(core.stormyBanks, 0u);
    CHECK_EQUAL(core.storms[2].history, 1ull);
}

// Linux's STORM_END_POLL_THRESHOLD: thirty quiet polls a second apart end it: the threshold put back, the bank off the
// poll, no timer; the interval back to the longest.
TEST(stormEndsAfterThirtyQuietPolls) {
    reset("", intel(), CAP_CMCI_10_BANKS);
    REQUIRE(start(&core));
    for (uint64_t second = 0; second < 5; second++) {
        interruptAt(2, second);
    }
    core.interval_ns = 10 * SECOND;
    for (uint64_t second = 5; second < 34; second++) {
        now_ns = second * SECOND;
        mcePolled(&core, mcePoll(&core, 0) != 0);
    }
    CHECK_EQUAL(core.stormyBanks, 1u);
    CHECK_EQUAL(core.interval_ns, 10 * SECOND);
    now_ns = 34 * SECOND;
    mcePoll(&core, 0);
    CHECK(logged("] CPU0 BANK2 CMCI storm subsided\n"));
    CHECK_EQUAL(*slot(ctl2(2)), 1ull << 30 | 1);
    CHECK_EQUAL(core.pollBanks, 0ull);
    CHECK_EQUAL(mcePollDelay(&core), 0ull);
    CHECK_EQUAL(core.interval_ns, 300 * SECOND);
}

// An error during the storm keeps it: the thirty quiet polls count from the last error.
TEST(stormLastsWhileErrorsCome) {
    reset("", intel(), CAP_CMCI_10_BANKS);
    REQUIRE(start(&core));
    for (uint64_t second = 0; second < 5; second++) {
        interruptAt(2, second);
    }
    for (uint64_t second = 5; second < 60; second++) {
        now_ns = second * SECOND;
        if (second == 30) {
            *slot(legacy(2, 1)) = CORRECTED;
        }
        mcePoll(&core, 0);
    }
    CHECK_EQUAL(core.stormyBanks, 1u);
    now_ns = 60 * SECOND;
    mcePoll(&core, 0);
    CHECK_EQUAL(core.stormyBanks, 0u);
}

// A bank without CMCI storms too, polled each second while it does (Linux's), and stays polled after; no CTL2 is
// written, as it has none (ours: Linux's cmci_set_threshold writes it).
TEST(stormOnAPolledBank) {
    reset("", QEMU64, CAP_10_BANKS);
    REQUIRE(start(&core));
    for (uint64_t second = 0; second < 5; second++) {
        now_ns = second * SECOND;
        *slot(legacy(6, 1)) = CORRECTED;
        mcePoll(&core, 0);
    }
    CHECK(logged("] CPU0 BANK6 CMCI storm detected\n"));
    CHECK_EQUAL(mcePollDelay(&core), SECOND);
    CHECK_EQUAL(writeIndex(ctl2(6)), -1);
    for (uint64_t second = 5; second < 35; second++) {
        now_ns = second * SECOND;
        mcePoll(&core, 0);
    }
    CHECK(logged("] CPU0 BANK6 CMCI storm subsided\n"));
    CHECK_EQUAL(core.pollBanks, 0x3ffull);
    CHECK_EQUAL(mcePollDelay(&core), 300 * SECOND);
}

// A bank whose CMCI would not turn on never storms (Linux's poll_only); nor does any with mce=no_cmci.
TEST(stormNotTrackedWhereLinuxDoesNot) {
    reset("", intel(), CAP_CMCI_10_BANKS);
    readOnly = ctl2(3);
    REQUIRE(start(&core));
    for (uint64_t second = 0; second < 10; second++) {
        now_ns = second * SECOND;
        *slot(legacy(3, 1)) = CORRECTED;
        mcePoll(&core, 0);
    }
    CHECK_EQUAL(core.stormyBanks, 0u);
    reset("mce=no_cmci", QEMU64, CAP_10_BANKS);
    REQUIRE(start(&core));
    for (uint64_t second = 0; second < 10; second++) {
        now_ns = second * SECOND;
        *slot(legacy(3, 1)) = CORRECTED;
        mcePoll(&core, 0);
    }
    CHECK_EQUAL(core.stormyBanks, 0u);
}

// Only corrected errors count (Linux's mce_is_correctable): an uncorrected one, or AMD's deferred, does not.
TEST(stormCountsOnlyCorrectedErrors) {
    reset("", QEMU64, CAP_10_BANKS);
    REQUIRE(start(&core));
    for (uint64_t second = 0; second < 10; second++) {
        now_ns = second * SECOND;
        *slot(legacy(6, 1)) = second % 2 == 0 ? UNCORRECTED : CORRECTED | 1ull << 44;
        mcePollBanks(&core, MCE_POLL_UC, core.pollBanks);
    }
    CHECK_EQUAL(core.stormyBanks, 0u);
}

// Linux's cmci_claim_bank: a bank left at the storm's threshold by its last owner storms on: polled each second, its
// own threshold 1 once the storm ends. Its history is all errors (Linux's mce_inherit_storm), so thirty quiet reads end
// it, the recheck at start the first.
TEST(stormInheritedFromTheLastOwner) {
    reset("", intel(), CAP_CMCI_10_BANKS);
    *slot(ctl2(3)) = 32749;
    REQUIRE(start(&core));
    CHECK(logged("] mce: CPU0 BANK3 CMCI inherited storm\n"));
    CHECK_EQUAL(*slot(ctl2(3)), 1ull << 30 | 32749);
    CHECK_EQUAL(core.pollBanks, 1ull << 3);
    CHECK_EQUAL(mcePollDelay(&core), SECOND);
    for (uint64_t second = 1; second < 29; second++) {
        now_ns = second * SECOND;
        mcePoll(&core, 0);
    }
    CHECK_EQUAL(core.stormyBanks, 1u);
    now_ns = 29 * SECOND;
    mcePoll(&core, 0);
    CHECK_EQUAL(core.stormyBanks, 0u);
    CHECK_EQUAL(*slot(ctl2(3)), 1ull << 30 | 1);
}

// --- AMD's threshold and deferred interrupts ---

static constexpr uint64_t CAP_4_BANKS = 4 | 1ull << 8;
static constexpr uint64_t MISC_VALID = 1ull << 63;
static constexpr uint64_t MISC_CNTP = 1ull << 62;
static constexpr uint64_t MISC_LOCKED = 1ull << 61;
static constexpr uint64_t MISC_INTP = 1ull << 60;
// A counter set up: counting (51), interrupting by the APIC (50:49 = 1), one error from overflow (0xffe).
static constexpr uint64_t MISC_ARMED = 1ull << 51 | 1ull << 49 | 0xffeull << 32;
static constexpr uint64_t CONFIG_INT_PRESENT = 1ull << 10;
static constexpr uint64_t CONFIG_DEFERRED_SUPPORTED = 1ull << 5;

// Zen 3 with SUCCOR, so Linux sets up its interrupts.
static struct MceCpu zen(void) {
    struct MceCpu cpu = ZEN;
    cpu.succor = true;
    return cpu;
}

// Four SMCA banks: firmware put the threshold interrupt at extended LVT entry 1 and deferred errors at 2; every bank
// can interrupt both ways; banks 0-2 have a free counter, bank 3's is firmware's.
static void zenBanks(void) {
    *slot(0xc0000410) = 1 << 12 | 2 << 4;
    for (unsigned bank = 0; bank < 4; bank++) {
        *slot(smca(bank, 4)) = CONFIG_INT_PRESENT | CONFIG_DEFERRED_SUPPORTED;
        *slot(smca(bank, 3)) = MISC_VALID | MISC_CNTP | (bank < 3 ? MISC_INTP : MISC_LOCKED);
    }
}

// Linux's smca_enable_interrupt_vectors, smca_configure and threshold_restart_block: the entries firmware named set to
// 0xf9 and 0xf4; each bank's CONFIG asks for both interrupts, but deferred errors firmware already sends elsewhere
// (bank 2's, to SMI); each free counter interrupts at its next error (ours: 1, Linux's 4095), so its bank leaves the
// poll; firmware's counter is left alone, its bank polled.
TEST(amdSmcaInterruptsCoverItsBanks) {
    reset("", zen(), CAP_4_BANKS);
    zenBanks();
    *slot(smca(2, 4)) |= 2ull << 37;
    REQUIRE(start(&core));
    CHECK_EQUAL(*slot(smca(2, 4)),
                CONFIG_INT_PRESENT | CONFIG_DEFERRED_SUPPORTED | 1ull << 32 | 1ull << 40 | 2ull << 37);
    CHECK_EQUAL(apicRegisters[0][0x51], 0xf9u);
    CHECK_EQUAL(apicRegisters[0][0x52], 0xf4u);
    CHECK(logged("] LVT offset 1 assigned for vector 0xf9\n"));
    CHECK(logged("] LVT offset 2 assigned for vector 0xf4\n"));
    CHECK_EQUAL(*slot(smca(0, 4)),
                CONFIG_INT_PRESENT | CONFIG_DEFERRED_SUPPORTED | 1ull << 32 | 1ull << 40 | 1ull << 37);
    CHECK_EQUAL(*slot(smca(0, 3)), MISC_VALID | MISC_CNTP | MISC_INTP | MISC_ARMED);
    CHECK_EQUAL(*slot(smca(3, 3)), MISC_VALID | MISC_CNTP | MISC_LOCKED);
    CHECK_EQUAL(core.thresholdBanks, 0xfull);
    CHECK_EQUAL(core.deferredBanks, 0xbull);
    CHECK_EQUAL(core.pollBanks, 1ull << 3);
    CHECK(logged("] mce: CPU 0: 4 banks (SMCA), 3 by interrupt, 1 polled every 300 s\n"));
}

// Without SUCCOR Linux sets up neither interrupt: every bank polled, nothing written but McaX.
TEST(amdSmcaWithoutSuccorIsPolled) {
    reset("", ZEN, CAP_4_BANKS);
    zenBanks();
    REQUIRE(start(&core));
    CHECK_EQUAL(apicWrites, 0u);
    CHECK_EQUAL(*slot(smca(0, 4)), CONFIG_INT_PRESENT | CONFIG_DEFERRED_SUPPORTED | 1ull << 32);
    CHECK_EQUAL(*slot(smca(0, 3)), MISC_VALID | MISC_CNTP | MISC_INTP);
    CHECK_EQUAL(core.pollBanks, 0xfull);
}

// Linux's reserve_eilvt_offset: every core's entry carries the same vector; "assigned" said once.
TEST(amdCoresShareTheEntries) {
    reset("", zen(), CAP_4_BANKS);
    zenBanks();
    REQUIRE(start(&core));
    struct MceCore second = secondCore(zen());
    REQUIRE(start(&second));
    CHECK_EQUAL(apicRegisters[1][0x51], 0xf9u);
    CHECK_EQUAL(apicRegisters[1][0x52], 0xf4u);
    CHECK_EQUAL(timesLogged("LVT offset 1 assigned"), 1u);
    CHECK_EQUAL(second.pollBanks, 1ull << 3);
}

// Linux's setup_APIC_eilvt: an entry another core holds for another vector, or this core's own, is firmware's bug:
// that interrupt stays off, its banks polled; the other interrupt still comes.
// clang-format off: it would cut the expected lines into pieces.
static const char ANOTHER_CPUS[] =
    "] [Firmware Bug]: cpu 0, try to use APIC510 (LVT offset 1) for vector 0xf9, but the register is already in use "
    "for vector 0xf0 on another cpu\n";
static const char THIS_CPUS[] =
    "] [Firmware Bug]: cpu 0, try to use APIC520 (LVT offset 2) for vector 0xf4, but the register is already in use "
    "for vector 0xf0 on this cpu\n";
static const char INVALID_OFFSET[] =
    "] [Firmware Bug]: cpu 0, invalid threshold interrupt offset 1 for bank 5, block 0 "
    "(MSR00000417=0xd020000000000000)\n";
// clang-format on

TEST(amdEntryInUseIsFirmwaresBug) {
    reset("", zen(), CAP_4_BANKS);
    zenBanks();
    shared.eilvt[1] = 0xf0;
    REQUIRE(start(&core));
    CHECK(logged(ANOTHER_CPUS));
    CHECK_EQUAL(core.thresholdBanks, 0ull);
    CHECK_EQUAL(core.deferredBanks, 0xfull);
    CHECK_EQUAL(core.pollBanks, 0xfull);
    reset("", zen(), CAP_4_BANKS);
    zenBanks();
    apicRegisters[0][0x52] = 0xf0;
    REQUIRE(start(&core));
    CHECK(logged(THIS_CPUS));
    CHECK_EQUAL(core.deferredBanks, 0ull);
    CHECK_EQUAL(core.pollBanks, 1ull << 3);
}

// Linux's amd_threshold_interrupt reads the banks; amd_clear_bank sets the counter going again: overflow cleared, one
// error from it.
TEST(amdCounterInterruptsAgainOnceCleared) {
    reset("", zen(), CAP_4_BANKS);
    zenBanks();
    REQUIRE(start(&core));
    *slot(smca(1, 3)) = MISC_VALID | MISC_CNTP | MISC_INTP | 1ull << 51 | 1ull << 49 | 1ull << 48 | 0xfffull << 32;
    *slot(smca(1, 1)) = CORRECTED;
    CHECK_EQUAL(mceThresholdInterrupt(&core), 1u);
    CHECK_EQUAL(*slot(smca(1, 1)), 0ull);
    CHECK_EQUAL(*slot(smca(1, 3)), MISC_VALID | MISC_CNTP | MISC_INTP | MISC_ARMED);
}

// Linux's amd_deferred_error_interrupt: a deferred error in DESTAT read and cleared.
TEST(amdDeferredInterruptReadsItsBanks) {
    reset("", zen(), CAP_4_BANKS);
    zenBanks();
    REQUIRE(start(&core));
    *slot(smca(2, 8)) = 1ull << 63 | 1ull << 44;
    CHECK_EQUAL(mceDeferredInterrupt(&core), 1u);
    CHECK(logged("Bank 2: 8000100000000000\n"));
    CHECK_EQUAL(*slot(smca(2, 8)), 0ull);
}

// Linux's mce_amd_handle_storm: a storming bank's counter stops interrupting and the bank is polled each second; once
// it ends the counter interrupts again, one error from overflow, and the bank leaves the poll (ours: Linux polls every
// AMD bank anyway).
TEST(amdStormQuietsTheCounter) {
    reset("", zen(), CAP_4_BANKS);
    zenBanks();
    REQUIRE(start(&core));
    for (uint64_t second = 0; second < 5; second++) {
        now_ns = second * SECOND;
        *slot(smca(1, 1)) = CORRECTED;
        mceThresholdInterrupt(&core);
    }
    CHECK(logged("] CPU0 BANK1 CMCI storm detected\n"));
    CHECK_EQUAL(*slot(smca(1, 3)) & 3ull << 49, 0ull);
    CHECK_EQUAL(core.pollBanks, 1ull << 1 | 1ull << 3);
    for (uint64_t second = 5; second < 35; second++) {
        now_ns = second * SECOND;
        mcePoll(&core, 0);
    }
    CHECK(logged("] CPU0 BANK1 CMCI storm subsided\n"));
    CHECK_EQUAL(*slot(smca(1, 3)), MISC_VALID | MISC_CNTP | MISC_INTP | MISC_ARMED);
    CHECK_EQUAL(core.pollBanks, 1ull << 3);
}

// SMCA's next counters, MISC1-4 at 0xa-0xd, followed while the last block's pointer is not 0.
TEST(amdSmcaWalksTheBlocks) {
    reset("", zen(), CAP_4_BANKS);
    zenBanks();
    *slot(smca(0, 3)) |= 1ull << 24;
    *slot(smca(0, 0xa)) = MISC_VALID | MISC_CNTP | MISC_INTP;
    *slot(smca(0, 0xb)) = MISC_VALID | MISC_CNTP | MISC_INTP;
    REQUIRE(start(&core));
    CHECK_EQUAL(*slot(smca(0, 0xa)), MISC_VALID | MISC_CNTP | MISC_INTP | MISC_ARMED);
    CHECK_EQUAL(*slot(smca(0, 0xb)), MISC_VALID | MISC_CNTP | MISC_INTP);
    CHECK_EQUAL(core.amdBlocks[0], 3u);
}

// Before Zen: the entry is the one MISC0 names, set up by the first block, checked against the others (Linux's
// lvt_off_valid); bank 4, the northbridge's, can always interrupt. A block naming another entry is firmware's bug, its
// bank polled. Only MISC0 is used: its pointer is not followed, not even to where SMCA's MISC1 would be.
TEST(amdBeforeZenUsesMisc0sEntry) {
    struct MceCpu family10 = QEMU64;
    family10.family = 0x10;
    reset("", family10, 6 | 1ull << 8);
    for (unsigned bank = 0; bank < 5; bank++) {
        *slot(legacy(bank, 3)) = MISC_VALID | MISC_CNTP | (bank == 4 ? 0 : MISC_INTP) | 1ull << 52;
    }
    *slot(legacy(0, 3)) |= 1ull << 24;
    *slot(legacy(0, 3) + 7) = MISC_VALID | MISC_CNTP | MISC_INTP;
    *slot(legacy(5, 3)) = MISC_VALID | MISC_CNTP | MISC_INTP | 2ull << 52;
    REQUIRE(start(&core));
    CHECK_EQUAL(apicRegisters[0][0x51], 0xf9u);
    CHECK_EQUAL(*slot(legacy(1, 3)), MISC_VALID | MISC_CNTP | MISC_INTP | 1ull << 52 | MISC_ARMED);
    CHECK_EQUAL(*slot(legacy(4, 3)), MISC_VALID | MISC_CNTP | 1ull << 52 | MISC_ARMED);
    CHECK(logged(INVALID_OFFSET));
    CHECK_EQUAL(core.pollBanks, 1ull << 5);
    CHECK_EQUAL(writeIndex(0xc0000408), -1);
    CHECK_EQUAL(core.amdBlocks[0], 1u);
}

// Linux's disable_err_thresholding: family 0x15's bank 4 counters, and family 0x17 models 0x10-0x2f's IF bank
// (erratum 1114), turned off with HWCR's McStatusWrEn on meanwhile; their banks stay polled.
TEST(amdTurnsOffBadCounters) {
    struct MceCpu family15 = QEMU64;
    family15.family = 0x15;
    reset("", family15, 6 | 1ull << 8);
    *slot(0x413) = MISC_VALID | MISC_CNTP | MISC_INTP | 1ull << 52;
    *slot(0xc0000408) = MISC_VALID | MISC_CNTP;
    REQUIRE(start(&core));
    CHECK_EQUAL(*slot(0x413), MISC_VALID | MISC_INTP | 1ull << 52);
    CHECK_EQUAL(*slot(0xc0000408), MISC_VALID);
    int on = writeIndex(0xc0010015);
    REQUIRE(on >= 0);
    CHECK_EQUAL(writtenValues[on], 1ull << 18);
    CHECK_EQUAL(*slot(0xc0010015), 0ull);
    CHECK((core.pollBanks >> 4 & 1) != 0);
    struct MceCpu zen1 = zen();
    zen1.family = 0x17;
    zen1.model = 0x18;
    reset("", zen1, CAP_4_BANKS);
    zenBanks();
    *slot(smca(1, 5)) = 0xb0ull << 32 | 1ull << 48;
    REQUIRE(start(&core));
    CHECK_EQUAL(*slot(smca(1, 3)), MISC_VALID | MISC_INTP);
    CHECK_EQUAL(core.pollBanks, 1ull << 1 | 1ull << 3);
}
