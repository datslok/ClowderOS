#include "arch/paging.h"
#include "arch/preempt.h"
#include "log/log.h"
#include "log_helpers.h"
#include "mm/layout.h"
#include "mm/tlb.h"
#include "test.h"

#include <string.h>

static constexpr unsigned MOST_PAGES = 64;
// The cores runOnOthers plays, this one not counted.
static constexpr unsigned OTHER_CORES = 3;

// What each core flushed: this one at 0, the others after it.
struct Flushed {
    uint64_t pages[MOST_PAGES];
    unsigned pageCount;
    unsigned allCount;
};

static struct Flushed flushed[1 + OTHER_CORES];
static unsigned runningCore;

// AMD's broadcasts: each piece's first page and count, the whole flushes and the waits.
static uint64_t broadcastStarts[MOST_PAGES];
static uint64_t broadcastCounts[MOST_PAGES];
static unsigned broadcastPieces;
static unsigned broadcastAlls;
static unsigned broadcastWaits;

static bool othersReachable;
static unsigned othersAsked;
static unsigned unreachedCount;
static uint64_t unreachedStart;
static uint64_t unreachedSize;

// Each flush with preemption off, so no thread moves to a core it left out.
static void flushPage(void *context, uint64_t virtual) {
    (void)context;
    CHECK(preemptCountValue() != 0);
    struct Flushed *core = &flushed[runningCore];
    REQUIRE(core->pageCount < MOST_PAGES);
    core->pages[core->pageCount++] = virtual;
}

static void flushAll(void *context) {
    (void)context;
    flushed[runningCore].allCount++;
}

static void broadcastPages(void *context, uint64_t virtual, uint64_t pages) {
    (void)context;
    REQUIRE(broadcastPieces < MOST_PAGES);
    broadcastStarts[broadcastPieces] = virtual;
    broadcastCounts[broadcastPieces++] = pages;
}

static void broadcastAll(void *context) {
    (void)context;
    broadcastAlls++;
}

static void broadcastWait(void *context) {
    (void)context;
    CHECK(preemptCountValue() != 0);
    broadcastWaits++;
}

// Each other core runs run in turn, as the call-function interrupt would; none when they cannot be asked.
static bool runOnOthers(void *context, void (*run)(void *argument), void *argument) {
    (void)context;
    othersAsked++;
    if (!othersReachable) {
        return false;
    }
    for (runningCore = 1; runningCore <= OTHER_CORES; runningCore++) {
        run(argument);
    }
    runningCore = 0;
    CHECK(preemptCountValue() != 0);
    return true;
}

static void unreached(void *context, uint64_t start, uint64_t size) {
    (void)context;
    unreachedCount++;
    unreachedStart = start;
    unreachedSize = size;
}

// One core: the boot before the others start, as the Windows tests of the other systems use it.
static const struct TlbOps oneCore = {.flushPage = flushPage, .flushAll = flushAll};

static const struct TlbOps cores = {
    .flushPage = flushPage, .flushAll = flushAll, .runOnOthers = runOnOthers, .unreached = unreached};

static constexpr uint64_t BROADCAST_MOST = 4;

static const struct TlbOps amd = {
    .flushPage = flushPage,
    .flushAll = flushAll,
    .broadcastPages = broadcastPages,
    .broadcastAll = broadcastAll,
    .broadcastWait = broadcastWait,
    .broadcastMost = BROADCAST_MOST,
    .runOnOthers = runOnOthers,
    .unreached = unreached,
};

static void reset(void) {
    for (unsigned core = 0; core <= OTHER_CORES; core++) {
        flushed[core] = (struct Flushed){};
    }
    runningCore = 0;
    broadcastPieces = 0;
    broadcastAlls = 0;
    broadcastWaits = 0;
    othersReachable = true;
    othersAsked = 0;
    unreachedCount = 0;
}

static void flush(const struct TlbOps *ops, uint64_t start, uint64_t size) {
    reset();
    tlbFlushKernelRange(ops, start, size);
}

TEST(upToTheCeilingEachPageIsFlushed) {
    flush(&oneCore, VMALLOC_FIXED_START, TLB_SINGLE_PAGE_FLUSH_CEILING * PAGE_SIZE);
    CHECK_EQUAL(flushed[0].allCount, 0u);
    REQUIRE_EQUAL(flushed[0].pageCount, TLB_SINGLE_PAGE_FLUSH_CEILING);
    for (unsigned index = 0; index < flushed[0].pageCount; index++) {
        CHECK_EQUAL(flushed[0].pages[index], VMALLOC_FIXED_START + index * PAGE_SIZE);
    }
}

TEST(pastTheCeilingTheWholeTlbIsFlushed) {
    flush(&oneCore, VMALLOC_FIXED_START, (TLB_SINGLE_PAGE_FLUSH_CEILING + 1) * PAGE_SIZE);
    CHECK_EQUAL(flushed[0].allCount, 1u);
    CHECK_EQUAL(flushed[0].pageCount, 0u);
    flush(&oneCore, VMALLOC_FIXED_START, PAGE_SIZE_2M);
    CHECK_EQUAL(flushed[0].allCount, 1u);
}

// Part of a page counts as the page; nothing for nothing, not even a call to the others.
TEST(aSizeIsRoundedUpToPages) {
    flush(&oneCore, VMALLOC_FIXED_START, PAGE_SIZE + 1);
    CHECK_EQUAL(flushed[0].pageCount, 2u);
    flush(&cores, VMALLOC_FIXED_START, 0);
    CHECK_EQUAL(flushed[0].pageCount + flushed[0].allCount + othersAsked, 0u);
}

// Every other core flushes what this one does, by the same rule: the pages, or all past the ceiling.
TEST(everyOtherCoreFlushesTheSamePages) {
    flush(&cores, VMALLOC_FIXED_START, 3 * PAGE_SIZE);
    CHECK_EQUAL(othersAsked, 1u);
    for (unsigned core = 0; core <= OTHER_CORES; core++) {
        REQUIRE_EQUAL(flushed[core].pageCount, 3u);
        for (unsigned index = 0; index < 3; index++) {
            CHECK_EQUAL(flushed[core].pages[index], VMALLOC_FIXED_START + index * PAGE_SIZE);
        }
        CHECK_EQUAL(flushed[core].allCount, 0u);
    }
    flush(&cores, VMALLOC_FIXED_START, PAGE_SIZE_2M);
    for (unsigned core = 0; core <= OTHER_CORES; core++) {
        CHECK_EQUAL(flushed[core].allCount, 1u);
        CHECK_EQUAL(flushed[core].pageCount, 0u);
    }
    CHECK_EQUAL(unreachedCount, 0u);
}

// Others that cannot be asked are told, with the range: this core has still flushed its own.
TEST(othersNotReachedAreTold) {
    reset();
    othersReachable = false;
    tlbFlushKernelRange(&cores, VMALLOC_FIXED_START, 2 * PAGE_SIZE);
    CHECK_EQUAL(flushed[0].pageCount, 2u);
    REQUIRE_EQUAL(unreachedCount, 1u);
    CHECK_EQUAL(unreachedStart, VMALLOC_FIXED_START);
    CHECK_EQUAL(unreachedSize, 2 * PAGE_SIZE);
}

// The try says whether the others were reached, and tells no one.
TEST(aTrySaysWhetherTheOthersWereReached) {
    reset();
    CHECK(tlbTryFlushKernelRange(&cores, VMALLOC_FIXED_START, PAGE_SIZE));
    reset();
    othersReachable = false;
    CHECK(!tlbTryFlushKernelRange(&cores, VMALLOC_FIXED_START, PAGE_SIZE));
    CHECK_EQUAL(flushed[0].pageCount, 1u);
    CHECK_EQUAL(unreachedCount, 0u);
    reset();
    CHECK(tlbTryFlushKernelRange(&oneCore, VMALLOC_FIXED_START, PAGE_SIZE));
}

// INVLPGB: pieces of at most its count, 4 KiB steps, one wait at the end; no other core asked, no local flush.
TEST(broadcastsGoInPiecesThenOneWait) {
    flush(&amd, VMALLOC_FIXED_START, 10 * PAGE_SIZE);
    REQUIRE_EQUAL(broadcastPieces, 3u);
    CHECK_EQUAL(broadcastStarts[0], VMALLOC_FIXED_START);
    CHECK_EQUAL(broadcastCounts[0], BROADCAST_MOST);
    CHECK_EQUAL(broadcastStarts[1], VMALLOC_FIXED_START + BROADCAST_MOST * PAGE_SIZE);
    CHECK_EQUAL(broadcastCounts[1], BROADCAST_MOST);
    CHECK_EQUAL(broadcastStarts[2], VMALLOC_FIXED_START + 2 * BROADCAST_MOST * PAGE_SIZE);
    CHECK_EQUAL(broadcastCounts[2], 2u);
    CHECK_EQUAL(broadcastWaits, 1u);
    CHECK_EQUAL(broadcastAlls, 0u);
    CHECK_EQUAL(othersAsked + flushed[0].pageCount + flushed[0].allCount, 0u);
}

TEST(aBroadcastWithinItsCountIsOnePiece) {
    flush(&amd, VMALLOC_FIXED_START, BROADCAST_MOST * PAGE_SIZE);
    REQUIRE_EQUAL(broadcastPieces, 1u);
    CHECK_EQUAL(broadcastCounts[0], BROADCAST_MOST);
    CHECK_EQUAL(broadcastWaits, 1u);
}

// Past the ceiling, one broadcast of everything, waited for.
TEST(pastTheCeilingOneBroadcastFlushesAll) {
    flush(&amd, VMALLOC_FIXED_START, (TLB_SINGLE_PAGE_FLUSH_CEILING + 1) * PAGE_SIZE);
    CHECK_EQUAL(broadcastAlls, 1u);
    CHECK_EQUAL(broadcastPieces, 0u);
    CHECK_EQUAL(broadcastWaits, 1u);
}

// The broadcast needs no other core asked, so it reaches them with interrupts off too.
TEST(aBroadcastReachesOthersThatCannotBeAsked) {
    reset();
    othersReachable = false;
    CHECK(tlbTryFlushKernelRange(&amd, VMALLOC_FIXED_START, PAGE_SIZE));
    CHECK_EQUAL(broadcastPieces, 1u);
}

static struct TlbCpu zen(unsigned family, unsigned model) {
    return (struct TlbCpu){.amd = true, .family = family, .model = model, .invlpgb = true, .invlpgbCount = 7};
}

// CPUID 0x80000008 EDX[15:0] counts the pages past the first, so one more; nothing without the feature.
TEST(theBroadcastCountIsCpuidsPlusOne) {
    CHECK_EQUAL(tlbBroadcastFor(zen(0x19, 0x61)).mostPages, 8u);
    struct TlbCpu most = zen(0x19, 0x61);
    most.invlpgbCount = 0xffff;
    CHECK_EQUAL(tlbBroadcastFor(most).mostPages, 0x10000u);
    struct TlbCpu without = zen(0x19, 0x61);
    without.invlpgb = false;
    CHECK_EQUAL(tlbBroadcastFor(without).mostPages, 0u);
}

// Linux clears INVLPGB on every Zen 2, whose CPUID some clients misreport.
TEST(zen2NeverBroadcasts) {
    unsigned models[] = {0x30, 0x4f, 0x60, 0x7f, 0x90, 0x91, 0xa0, 0xaf};
    for (unsigned index = 0; index < sizeof(models) / sizeof(models[0]); index++) {
        CHECK_EQUAL(tlbBroadcastFor(zen(0x17, models[index])).mostPages, 0u);
    }
    CHECK_EQUAL(tlbBroadcastFor(zen(0x17, 0x50)).mostPages, 8u);
}

// Zen 5 without erratum 1718's microcode fix waits twice; Zen 4, Zen 6 and other vendors once.
TEST(zen5WithoutTheFixWaitsTwice) {
    unsigned models[] = {0x00, 0x2f, 0x40, 0x4f, 0x60, 0x7f, 0xd0, 0xd7};
    for (unsigned index = 0; index < sizeof(models) / sizeof(models[0]); index++) {
        CHECK(tlbBroadcastFor(zen(0x1a, models[index])).syncTwice);
    }
    struct TlbCpu fixed = zen(0x1a, 0x44);
    fixed.tlbsyncFixed = true;
    CHECK(!tlbBroadcastFor(fixed).syncTwice);
    CHECK(!tlbBroadcastFor(zen(0x1a, 0x50)).syncTwice);
    CHECK(!tlbBroadcastFor(zen(0x19, 0x61)).syncTwice);
    struct TlbCpu other = zen(0x1a, 0x44);
    other.amd = false;
    CHECK(!tlbBroadcastFor(other).syncTwice);
}

static void ignore(void *, const char *, va_list) {}

// What cpu gets after line; logged is the line of Linux's that must come with it, nullptr for none.
static struct TlbPcid pcidAfter(const char *line, struct TlbCpu cpu, const char *logged) {
    const struct SettingsReport quiet = {.error = ignore, .notice = ignore};
    struct SettingsUnknown unknown;
    settingsApply(line, &tlbSettings, 1, &quiet, &unknown);
    static struct Collected collected;
    static struct LogConsole console;
    collectFromNow(&kernelLog, &console, &collected);
    struct TlbPcid pcid = tlbPcidFor(&kernelLog, cpu);
    logRemoveConsole(&kernelLog, &console);
    if (logged == nullptr) {
        CHECK_EQUAL(collected.length, (size_t)0);
    } else {
        CHECK(strstr(collected.text, logged) != nullptr);
    }
    return pcid;
}

static struct TlbCpu intel(unsigned model, uint32_t microcode) {
    return (struct TlbCpu){.intel = true,
                           .family = 6,
                           .model = model,
                           .microcode = microcode,
                           .globalPages = true,
                           .pcid = true,
                           .invpcid = true};
}

TEST(pcidFollowsTheCpuAndLinuxsSettings) {
    struct TlbCpu kabyLake = intel(0x8e, 0);
    struct TlbPcid both = pcidAfter("", kabyLake, nullptr);
    CHECK(both.pcid && both.invpcid);
    struct TlbPcid none = pcidAfter("nopcid", kabyLake, "nopcid: PCID feature disabled");
    CHECK(!none.pcid && none.invpcid);
    struct TlbPcid alone = pcidAfter("nopcid=0 noinvpcid", kabyLake, "noinvpcid: INVPCID feature disabled");
    CHECK(alone.pcid && !alone.invpcid);
    struct TlbPcid old = pcidAfter("nopcid noinvpcid", (struct TlbCpu){.globalPages = true}, nullptr);
    CHECK(!old.pcid && !old.invpcid);
    struct TlbCpu noGlobals = kabyLake;
    noGlobals.globalPages = false;
    CHECK(!pcidAfter("nopcid=0 noinvpcid=0", noGlobals, nullptr).pcid);
}

// Linux's invlpg_miss_ids, each a revision short of its fix and at it.
TEST(pcidIsOffWhereInvlpgMissesGlobalPages) {
    const struct {
        unsigned model;
        uint32_t fixed;
    } misses[] = {{0x97, 0x2e}, {0x9a, 0x42c}, {0xbe, 0x11}, {0xb7, 0x118}, {0xba, 0x4117}, {0xbf, 0x2e}};
    const char *line = "Incomplete global flushes, disabling PCID";
    for (size_t index = 0; index < sizeof(misses) / sizeof(misses[0]); index++) {
        CHECK(!pcidAfter("", intel(misses[index].model, misses[index].fixed - 1), line).pcid);
        CHECK(pcidAfter("", intel(misses[index].model, misses[index].fixed), nullptr).pcid);
    }
    struct TlbCpu other = intel(0x97, 0);
    other.intel = false;
    CHECK(pcidAfter("", other, nullptr).pcid);
    other = intel(0x97, 0);
    other.family = 0xf;
    CHECK(pcidAfter("", other, nullptr).pcid);
}
