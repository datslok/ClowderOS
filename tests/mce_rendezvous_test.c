// Intel's broadcast #MC as Linux's mce_start, mce_end and mce_reign (mce/rendezvous.c): one real core, the others
// played by a script run at each pause of its waits, which also moves the fake clock 100 ns (Linux's SPINUNIT).
#include "lib/bitmap.h"
#include "mce_helpers.h"

static constexpr unsigned CORES = 4;
static constexpr uint64_t MCG_GOOD = MCG_STATUS_RIPV | MCG_STATUS_EIPV | MCG_STATUS_MCIP;
static constexpr uint64_t FATAL = UNCORRECTED | MCI_STATUS_S | MCI_STATUS_PCC;
static constexpr uint64_t SURVIVABLE = UNCORRECTED | MCI_STATUS_S;

static struct MceCore others[CORES];
static uint64_t onlineCores;
static uint64_t missing[1];
static struct MceRendezvous rendezvous;
static void (*script)(void);

static struct MceCore *coreNumbered(unsigned number) {
    return number == core.cpu.cpu ? &core : &others[number];
}

static bool isOnline(unsigned number) {
    return (onlineCores >> number & 1) != 0;
}

static unsigned onlineCount(void) {
    return (unsigned)__builtin_popcountll(onlineCores);
}

static uint64_t readClock(void) {
    return now_ns;
}

static void relax(void) {
    now_ns += 100;
    if (script != nullptr) {
        script();
    }
}

static const struct MceRendezvousOps OPS = {
    .core = coreNumbered, .online = isOnline, .onlineCount = onlineCount, .now = readClock, .relax = relax};

// The real core numbered self among the online cores, Skylake's 10 banks; the others' banks empty.
static void meet(const char *settings, unsigned self, uint64_t online) {
    started(settings, SKYLAKE, CAP_10_BANKS);
    core.cpu.cpu = self;
    onlineCores = online;
    missing[0] = 0;
    rendezvous = (struct MceRendezvous){.ops = &OPS, .possible = CORES, .missing = missing};
    mceRendezvousInit(&rendezvous);
    core.rendezvous = &rendezvous;
    script = nullptr;
    for (unsigned number = 0; number < CORES; number++) {
        others[number] = secondCore(SKYLAKE);
        others[number].cpu.cpu = number;
        others[number].rendezvous = &rendezvous;
    }
}

// Core number arriving as Linux's mce_start: its no_way_out added, its order taken, no longer missing.
static void arrive(unsigned number, bool mustPanic) {
    rendezvous.globalNwo += mustPanic ? 1 : 0;
    rendezvous.callin++;
    bitmapClear(missing, number);
}

static struct McePanic verdict;
static bool broadcast(uint64_t mcgStatus) {
    *slot(MSR_MCG_STATUS) = mcgStatus;
    struct MceRegisters registers = {.ip = 0xffffffff80001234, .cs = 0x10, .tsc = 0x1000};
    verdict = (struct McePanic){};
    return mceHandle(&core, &registers, &verdict);
}

// Every counter back as between #MCs.
static bool countersBack(void) {
    return rendezvous.callin == 0 && rendezvous.executing == 0 && rendezvous.globalNwo == 0 && missing[0] == 0xf;
}

// Linux's monarch_timeout: 1 s on Intel from the Core Yonah, none elsewhere, mce=<µs> over both.
TEST(theMonarchWaitsASecondOnIntelFromTheCoreYonah) {
    started("", SKYLAKE, CAP_10_BANKS);
    CHECK_EQUAL(mceMonarchTimeout_ns(&core), 1'000'000'000u);
    core.cpu.model = 0xd;
    CHECK_EQUAL(mceMonarchTimeout_ns(&core), 0u);
    core.cpu.family = 0xf;
    CHECK_EQUAL(mceMonarchTimeout_ns(&core), 1'000'000'000u);
    started("", QEMU64, CAP_10_BANKS);
    CHECK_EQUAL(mceMonarchTimeout_ns(&core), 0u);
    started("mce=5000", QEMU64, CAP_10_BANKS);
    CHECK_EQUAL(mceMonarchTimeout_ns(&core), 5'000'000u);
}

// One core online is its own Monarch: its fatal error panics, nothing found is an unknown source, a survivable error
// goes on with every counter back.
TEST(aLoneCoreIsItsOwnMonarch) {
    meet("", 0, 0b1);
    *slot(legacy(1, 1)) = FATAL;
    CHECK(!broadcast(MCG_GOOD));
    CHECK_EQUAL(verdict.message, "Fatal machine check");
    CHECK_EQUAL(verdict.reason, "Processor context corrupt");
    CHECK(verdict.finalCore == &core);
    CHECK_EQUAL(verdict.final.bank, 1u);
    CHECK_EQUAL(*slot(legacy(1, 1)), FATAL);

    meet("", 0, 0b1);
    CHECK(!broadcast(MCG_GOOD));
    CHECK_EQUAL(verdict.message, "Fatal machine check from unknown source");
    CHECK(!verdict.hasFinal);

    meet("", 0, 0b1);
    *slot(legacy(2, 1)) = SURVIVABLE;
    CHECK(broadcast(MCG_GOOD));
    CHECK_EQUAL(*slot(legacy(2, 1)), 0u);
    CHECK(countersBack());
    CHECK_EQUAL(core.seenSeverity, MCE_NO_SEVERITY);
    CHECK_EQUAL(now_ns, 0u);
}

// A Subject scans only once the Monarch has (so a bank both see is cleared by one), then waits for the Monarch's
// reign.
static bool clearedBeforeTurn;
static void monarchScansFirst(void) {
    if (rendezvous.callin == 2 && rendezvous.executing == 0) {
        rendezvous.executing = 1;
    } else if (rendezvous.executing == 1 && now_ns >= 1'000) {
        clearedBeforeTurn = *slot(legacy(2, 1)) == 0;
        rendezvous.executing = 2;
    } else if (rendezvous.executing == 3) {
        rendezvous.callin = 0;
        mceRendezvousInit(&rendezvous);
        rendezvous.executing = 0;
    }
}

TEST(aSubjectScansInItsTurn) {
    meet("", 1, 0b11);
    arrive(0, false);
    script = monarchScansFirst;
    clearedBeforeTurn = true;
    *slot(legacy(2, 1)) = SURVIVABLE;
    CHECK(broadcast(MCG_GOOD));
    CHECK(!clearedBeforeTurn);
    CHECK_EQUAL(*slot(legacy(2, 1)), 0u);
    CHECK(mcePending(&core));
    CHECK(core.seenSeverity > MCE_KEEP_SEVERITY);
    CHECK(now_ns >= 1'000u);
    CHECK(countersBack());
}

// The Monarch waits for every core to scan, then panics for another core's fatal error, with that core's record;
// that core's no_way_out made this one's scan take even its corrected error, left in the bank.
static void subjectFindsAFatalError(void) {
    if (rendezvous.callin == 1) {
        arrive(1, true);
    } else if (rendezvous.executing == 2) {
        others[1].seenSeverity = MCE_PANIC_SEVERITY;
        others[1].seen = (struct MceRecord){.bank = 5, .status = FATAL, .mcgStatus = MCG_GOOD};
        rendezvous.executing = 3;
    }
}

TEST(theMonarchPanicsForAnotherCoresFatalError) {
    meet("", 0, 0b11);
    script = subjectFindsAFatalError;
    *slot(legacy(4, 1)) = CORRECTED;
    CHECK(!broadcast(MCG_GOOD));
    CHECK_EQUAL(verdict.message, "Fatal machine check");
    CHECK_EQUAL(verdict.reason, "Processor context corrupt");
    CHECK(verdict.finalCore == &others[1]);
    CHECK_EQUAL(verdict.final.bank, 5u);
    CHECK_EQUAL(rendezvous.panicked, 1);
    CHECK_EQUAL(*slot(legacy(4, 1)), CORRECTED);
    mcePanicReport(&core, &verdict, &log);
    const char *corrected = strstr(seen.text, "] mce: [Hardware Error]: CPU 0: Machine Check Exception: 7 Bank 4: ");
    const char *final = strstr(seen.text, "] mce: [Hardware Error]: CPU 1: Machine Check Exception: 7 Bank 5: b3");
    REQUIRE(corrected != nullptr && final != nullptr);
    CHECK(corrected < final);
}

// The records every core queued are printed in the panic: corrected ones of all cores first, then uncorrected ones.
static void subjectQueuedRecords(void) {
    if (rendezvous.callin == 1) {
        arrive(2, false);
    } else if (rendezvous.executing == 2) {
        others[2].pending[0] = (struct MceRecord){.bank = 3, .status = SURVIVABLE, .mcgStatus = MCG_GOOD};
        others[2].pending[1] = (struct MceRecord){.bank = 6, .status = CORRECTED | MCI_STATUS_S, .mcgStatus = MCG_GOOD};
        others[2].pendingTail = 2;
        rendezvous.executing = 3;
    }
}

TEST(thePanicPrintsEveryCoresRecords) {
    meet("", 0, 0b101);
    script = subjectQueuedRecords;
    *slot(legacy(1, 1)) = FATAL;
    CHECK(!broadcast(MCG_GOOD));
    mcePanicReport(&core, &verdict, &log);
    const char *corrected = strstr(seen.text, "CPU 2: Machine Check Exception: 7 Bank 6: ");
    const char *uncorrected = strstr(seen.text, "CPU 2: Machine Check Exception: 7 Bank 3: ");
    const char *final = strstr(seen.text, "CPU 0: Machine Check Exception: 7 Bank 1: ");
    REQUIRE(corrected != nullptr && uncorrected != nullptr && final != nullptr);
    CHECK(corrected < uncorrected && uncorrected < final);
    CHECK_EQUAL(others[2].pendingHead, 2u);
}

// Linux's four timeouts, mce=1000 (1 ms) each: a core that never arrives is named, if still online.
static void onlyCoreTwoArrives(void) {
    if (rendezvous.callin == 1) {
        arrive(2, false);
    }
}

TEST(aCoreThatNeverArrivesIsNamed) {
    meet("mce=1000", 0, 0b111);
    script = onlyCoreTwoArrives;
    *slot(legacy(2, 1)) = SURVIVABLE;
    CHECK(!broadcast(MCG_GOOD));
    CHECK_EQUAL(verdict.message, "Timeout: Not all CPUs entered broadcast exception handler");
    CHECK(!verdict.hasFinal);
    CHECK(verdict.notResponding);
    CHECK_EQUAL(missing[0], 0b10u);
    CHECK(now_ns >= 1'000'000u);
    CHECK(now_ns < 1'000'200u);
    CHECK_EQUAL(*slot(legacy(2, 1)), SURVIVABLE);
    mcePanicReport(&core, &verdict, &log);
    CHECK(logged("] mce: CPUs not responding to MCE broadcast (may include false positives): 1\n"));
}

static void everyoneArrived(void) {
    if (rendezvous.callin == 1) {
        arrive(core.cpu.cpu == 0 ? 1 : 0, false);
    }
}

TEST(aSubjectWhoseTurnNeverComesPanics) {
    meet("mce=1000", 1, 0b11);
    arrive(0, false);
    CHECK(!broadcast(MCG_GOOD));
    CHECK_EQUAL(verdict.message, "Timeout: Subject CPUs unable to finish machine check processing");
    CHECK(!verdict.notResponding);
}

TEST(aMonarchWhoseSubjectsNeverScanPanics) {
    meet("mce=1000", 0, 0b11);
    script = everyoneArrived;
    CHECK(!broadcast(MCG_GOOD));
    CHECK_EQUAL(verdict.message, "Timeout: Monarch CPU unable to finish machine check processing");
    CHECK(!verdict.notResponding);
}

static void monarchNeverReigns(void) {
    if (rendezvous.callin == 2 && rendezvous.executing == 0) {
        rendezvous.executing = 2;
    }
}

TEST(aSubjectWhoseMonarchNeverReignsPanics) {
    meet("mce=1000", 1, 0b11);
    arrive(0, false);
    script = monarchNeverReigns;
    CHECK(!broadcast(MCG_GOOD));
    CHECK_EQUAL(verdict.message, "Timeout: Monarch CPU did not finish machine check processing");
}

// With mce=0 (or no rendezvous) each core decides alone, as Linux's monarch_timeout 0: its own fatal error panics,
// nothing found goes on.
TEST(withoutATimeoutEachCoreDecidesAlone) {
    meet("mce=0", 0, 0b11);
    *slot(legacy(1, 1)) = FATAL;
    CHECK(!broadcast(MCG_GOOD));
    CHECK_EQUAL(verdict.message, "Fatal machine check on current CPU");
    CHECK_EQUAL(verdict.final.bank, 1u);

    meet("mce=0", 0, 0b11);
    CHECK(broadcast(MCG_GOOD));
    CHECK(countersBack());
    CHECK_EQUAL(now_ns, 0u);

    started("", SKYLAKE, CAP_10_BANKS);
    CHECK(broadcast(MCG_GOOD));
}

// Linux's mce_check_crashing_cpu: an offline core (as a stopped one) leaves at once when it can go on, MCIP cleared,
// its banks and counters untouched; without RIPV it handles the #MC.
TEST(anOfflineCoreLeavesTheBroadcast) {
    meet("", 1, 0b1);
    *slot(legacy(1, 1)) = FATAL;
    CHECK(broadcast(MCG_GOOD));
    CHECK_EQUAL(*slot(MSR_MCG_STATUS), 0u);
    CHECK_EQUAL(*slot(legacy(1, 1)), FATAL);
    CHECK_EQUAL(core.exceptions, 0u);
    CHECK_EQUAL(rendezvous.callin, 0);

    meet("", 1, 0b1);
    CHECK(!broadcast(MCG_STATUS_EIPV | MCG_STATUS_MCIP));
    CHECK_EQUAL(core.exceptions, 1u);
}

// Linux's mce_panicked: once one core's #MC panics, a core still waiting, or the second to reach the panic, waits
// for that panic (wait_for_panic) and prints nothing.
TEST(aSecondPanicWaitsForTheFirst) {
    meet("", 0, 0b11);
    rendezvous.panicked = 1;
    CHECK(!broadcast(MCG_GOOD));
    CHECK(verdict.waitForPanic);
    CHECK_EQUAL(verdict.message, "Panicing machine check CPU died");
    CHECK_EQUAL(now_ns, 0u);

    meet("", 0, 0b1);
    rendezvous.panicked = 1;
    *slot(legacy(1, 1)) = FATAL;
    CHECK(!broadcast(MCG_GOOD));
    CHECK(verdict.waitForPanic);
    CHECK_EQUAL(rendezvous.panicked, 2);
    mcePanicReport(&core, &verdict, &log);
    CHECK(!logged("Machine Check"));
}
