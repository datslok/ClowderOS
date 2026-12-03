// The MTRRs (mm/mtrr.h): the boot core's read, a core's copied as Linux's cache_cpu_init, on fake MSRs; Linux's
// lines (arch/x86/kernel/cpu/mtrr/generic.c, mtrr.c, if.c).
#include "log/log.h"
#include "log_helpers.h"
#include "mm/mtrr.h"
#include "settings/settings.h"
#include "test.h"

#include <stdio.h>
#include <string.h>

static struct Collected collected;
static struct LogConsole console;

static struct Log *startLog(void) {
    logRemoveConsole(&kernelLog, &console);
    collected = (struct Collected){0};
    collectFromNow(&kernelLog, &console, &collected);
    return &kernelLog;
}

static bool logged(const char *line) {
    return strstr(collected.text, line) != nullptr;
}

// A core's MSRs as a small table, unknown ones reading 0; every write and cache step kept in order as text.
static struct {
    uint32_t msr;
    uint64_t value;
} msrs[64];
static unsigned msrCount;
static char events[4096];
static unsigned writeCount;

static uint64_t *slot(uint32_t msr) {
    for (unsigned index = 0; index < msrCount; index++) {
        if (msrs[index].msr == msr) {
            return &msrs[index].value;
        }
    }
    msrs[msrCount] = (typeof(msrs[0])){.msr = msr};
    return &msrs[msrCount++].value;
}

static void event(const char *text) {
    strcat(events, text);
    strcat(events, " ");
}

static uint64_t fakeRead(void *, uint32_t msr) {
    return *slot(msr);
}

static void fakeWrite(void *, uint32_t msr, uint64_t value) {
    *slot(msr) = value;
    char text[48];
    snprintf(text, sizeof(text), "w%x=%llx", (unsigned)msr, (unsigned long long)value);
    event(text);
    writeCount++;
}

static void fakeCachesOff(void *) {
    event("off");
}

static void fakeFlushCaches(void *) {
    event("wbinvd");
}

static void fakeFlushTlb(void *) {
    event("tlb");
}

static void fakeCachesOn(void *) {
    event("on");
}

static const struct MtrrOps OPS = {
    .read = fakeRead,
    .write = fakeWrite,
    .cachesOff = fakeCachesOff,
    .flushCaches = fakeFlushCaches,
    .flushTlb = fakeFlushTlb,
    .cachesOn = fakeCachesOn,
};

// 39 bits: Linux's print rounds the high half's 7 bits up to 2 hex digits, so its widths are 5 digits, not 4.
static constexpr unsigned PHYSICAL_BITS = 39;
static const struct MtrrCpu INTEL = {
    .hasMtrr = true, .vendor = CPU_VENDOR_INTEL, .family = 6, .physicalBits = PHYSICAL_BITS, .core = 2};
static const struct MtrrCpu AMD = {
    .hasMtrr = true, .vendor = CPU_VENDOR_AMD, .family = 0x19, .physicalBits = PHYSICAL_BITS, .core = 2};

static constexpr uint64_t WB = 6;
static constexpr uint64_t ALL_WB = 0x0606060606060606;
static constexpr uint64_t ALL_WP = 0x0505050505050505;
static constexpr uint64_t DEF_TYPE = MTRR_DEF_TYPE_E | MTRR_DEF_TYPE_FE | WB;
// Pair 0: 2 GiB up to 4 GiB uncached, as firmware marks the PCI hole; pair 1 unused.
static constexpr uint64_t PAIR0_BASE = 0x80000000;
static constexpr uint64_t PAIR0_MASK = 0xff80000000 | MTRR_PHYSMASK_V;

// A core as QEMU's firmware sets one: 2 pairs, fixed ranges below 640 KiB write-back, the VGA hole uncached, the BIOS
// area write-protected from 0xc0000 for 128 KiB, the rest uncached.
static void freshCore(void) {
    msrCount = 0;
    events[0] = '\0';
    writeCount = 0;
    *slot(MSR_MTRR_CAP) = MTRR_CAP_FIX | 2;
    *slot(MSR_MTRR_DEF_TYPE) = DEF_TYPE;
    *slot(MSR_MTRR_PHYS_BASE0) = PAIR0_BASE;
    *slot(MSR_MTRR_PHYS_BASE0 + 1) = PAIR0_MASK;
    *slot(MSR_MTRR_FIX_64K_00000) = ALL_WB;
    *slot(MSR_MTRR_FIX_16K_80000) = ALL_WB;
    *slot(MSR_MTRR_FIX_16K_80000 + 1) = 0;
    for (uint32_t index = 0; index < 8; index++) {
        *slot(MSR_MTRR_FIX_4K_C0000 + index) = index < 4 ? ALL_WP : 0;
    }
}

static struct MtrrState state;

static void readBootCore(const struct MtrrCpu *cpu, bool debug) {
    freshCore();
    mtrrRead(&state, cpu, &OPS, startLog(), debug);
    events[0] = '\0';
    writeCount = 0;
}

// Linux's get_mtrr_state: MTRRcap's count and FIX, each pair, the 11 fixed MSRs, the default type and its E and FE.
TEST(theBootCoresMtrrsAreRead) {
    readBootCore(&INTEL, false);
    CHECK(state.used);
    CHECK_EQUAL(state.variableCount, 2u);
    CHECK(state.haveFixed);
    CHECK_EQUAL(state.defaultType, 6);
    CHECK_EQUAL(state.enabled, 3);
    CHECK_EQUAL(state.variable[0].base, PAIR0_BASE);
    CHECK_EQUAL(state.variable[0].mask, PAIR0_MASK);
    CHECK_EQUAL(state.variable[1].mask, 0u);
    CHECK_EQUAL(state.fixed[0], ALL_WB);
    CHECK_EQUAL(state.fixed[2], 0u);
    CHECK_EQUAL(state.fixed[3], ALL_WP);
    CHECK_EQUAL(state.fixed[10], 0u);
    CHECK_EQUAL(state.tom2, 0u);
    CHECK(!logged("MTRR"));
}

// Linux's mtrr_bp_init: no MTRR feature, "(not available)"; E clear, "by BIOS"; either way no core is touched.
TEST(mtrrsOffAreLeftAlone) {
    freshCore();
    struct MtrrCpu none = INTEL;
    none.hasMtrr = false;
    mtrrRead(&state, &none, &OPS, startLog(), false);
    CHECK(!state.used);
    CHECK(logged("] MTRRs disabled (not available)\n"));

    freshCore();
    *slot(MSR_MTRR_DEF_TYPE) = MTRR_DEF_TYPE_FE | WB;
    mtrrRead(&state, &INTEL, &OPS, startLog(), false);
    CHECK(!state.used);
    CHECK(logged("] MTRRs disabled by BIOS\n"));
    events[0] = '\0';
    CHECK_EQUAL(mtrrSync(&state, &INTEL, &OPS, startLog()), 0u);
    CHECK_EQUAL(events, "");
}

// Linux's cache_disable, mtrr_disable (the default type written with its type, E and FE clear), the copy, then
// cache_enable with the default type put back; a core alike gets only those two writes.
TEST(aCoreAlikeGetsOnlyLinuxsSteps) {
    readBootCore(&INTEL, false);
    freshCore();
    CHECK_EQUAL(mtrrSync(&state, &INTEL, &OPS, startLog()), 0u);
    CHECK_EQUAL(events, "off w2ff=0 wbinvd tlb w2ff=c06 on ");
}

// set_mtrr_var_ranges: a base or mask differing is written alone, and the core's change counted.
TEST(aDifferentPairIsWritten) {
    readBootCore(&INTEL, false);
    freshCore();
    *slot(MSR_MTRR_PHYS_BASE0 + 2) = 0x100000006;
    CHECK_EQUAL(mtrrSync(&state, &INTEL, &OPS, startLog()), (unsigned)MTRR_CHANGE_VARIABLE);
    CHECK_EQUAL(events, "off w2ff=0 wbinvd w202=0 tlb w2ff=c06 on ");
    CHECK_EQUAL(*slot(MSR_MTRR_PHYS_BASE0 + 2), 0u);
}

// Linux ignores a base's bits 8-11, a mask's 0-10 and every bit above the CPU's physical width.
TEST(reservedBitsAreNotDifferences) {
    readBootCore(&INTEL, false);
    freshCore();
    *slot(MSR_MTRR_PHYS_BASE0) = PAIR0_BASE | MTRR_PHYSBASE_RSVD | 1ull << PHYSICAL_BITS;
    *slot(MSR_MTRR_PHYS_BASE0 + 1) = PAIR0_MASK | MTRR_PHYSMASK_RSVD | 1ull << 63;
    CHECK_EQUAL(mtrrSync(&state, &INTEL, &OPS, startLog()), 0u);
    CHECK_EQUAL(writeCount, 2u);
    // The physical width's last bit is not reserved.
    *slot(MSR_MTRR_PHYS_BASE0 + 1) = PAIR0_MASK ^ 1ull << (PHYSICAL_BITS - 1);
    CHECK_EQUAL(mtrrSync(&state, &INTEL, &OPS, startLog()), (unsigned)MTRR_CHANGE_VARIABLE);
    CHECK_EQUAL(*slot(MSR_MTRR_PHYS_BASE0 + 1), PAIR0_MASK);
}

TEST(aDifferentFixedRangeIsWritten) {
    readBootCore(&INTEL, false);
    freshCore();
    *slot(MSR_MTRR_FIX_4K_C0000) = ALL_WB;
    *slot(MSR_MTRR_FIX_4K_C0000 + 7) = ALL_WB;
    CHECK_EQUAL(mtrrSync(&state, &INTEL, &OPS, startLog()), (unsigned)MTRR_CHANGE_FIXED);
    CHECK_EQUAL(events, "off w2ff=0 wbinvd w268=505050505050505 w26f=0 tlb w2ff=c06 on ");
}

// set_mtrr_state: a type or E and FE differing is the boot core's, the register's other bits kept.
TEST(aDifferentDefaultTypeIsTheBootCores) {
    readBootCore(&INTEL, false);
    freshCore();
    *slot(MSR_MTRR_DEF_TYPE) = MTRR_DEF_TYPE_E | 1ull << 40;
    CHECK_EQUAL(mtrrSync(&state, &INTEL, &OPS, startLog()), (unsigned)MTRR_CHANGE_DEFTYPE);
    CHECK_EQUAL(*slot(MSR_MTRR_DEF_TYPE), DEF_TYPE | 1ull << 40);
    // Only the fixed ranges off.
    *slot(MSR_MTRR_DEF_TYPE) = MTRR_DEF_TYPE_E | WB;
    CHECK_EQUAL(mtrrSync(&state, &INTEL, &OPS, startLog()), (unsigned)MTRR_CHANGE_DEFTYPE);
    CHECK_EQUAL(*slot(MSR_MTRR_DEF_TYPE), DEF_TYPE);
}

// k8_check_syscfg_dram_mod_en: AMD from family 0xf, on read and on each copy, with Linux's line; never on Intel, on
// Hygon or on older AMD.
TEST(amdsFixedRangeModifyBitIsCleared) {
    readBootCore(&AMD, false);
    freshCore();
    *slot(MSR_AMD64_SYSCFG) = SYSCFG_MTRR_FIX_DRAM_MODIFY | 1;
    CHECK_EQUAL(mtrrSync(&state, &AMD, &OPS, startLog()), 0u);
    CHECK(logged("] [Firmware Warn]: MTRR: CPU 2: SYSCFG[MtrrFixDramModEn] not cleared by BIOS, clearing this bit\n"));
    CHECK_EQUAL(*slot(MSR_AMD64_SYSCFG), 1u);
    CHECK_EQUAL(events, "off w2ff=0 wbinvd wc0010010=1 tlb w2ff=c06 on ");

    freshCore();
    *slot(MSR_AMD64_SYSCFG) = SYSCFG_MTRR_FIX_DRAM_MODIFY;
    struct MtrrCpu boot = AMD;
    boot.core = 0;
    mtrrRead(&state, &boot, &OPS, startLog(), false);
    CHECK(logged("] [Firmware Warn]: MTRR: CPU 0: SYSCFG[MtrrFixDramModEn] not cleared by BIOS"));

    const struct MtrrCpu others[] = {
        INTEL,
        {.hasMtrr = true, .vendor = CPU_VENDOR_HYGON, .family = 0x18, .physicalBits = PHYSICAL_BITS, .core = 2},
        {.hasMtrr = true, .vendor = CPU_VENDOR_AMD, .family = 0xe, .physicalBits = PHYSICAL_BITS, .core = 2}};
    for (size_t index = 0; index < sizeof(others) / sizeof(others[0]); index++) {
        readBootCore(&others[index], false);
        freshCore();
        *slot(MSR_AMD64_SYSCFG) = SYSCFG_MTRR_FIX_DRAM_MODIFY;
        mtrrSync(&state, &others[index], &OPS, startLog());
        CHECK_EQUAL(*slot(MSR_AMD64_SYSCFG), SYSCFG_MTRR_FIX_DRAM_MODIFY);
        CHECK(!logged("SYSCFG"));
    }
}

// amd_special_default_mtrr: AMD or Hygon from family 0xf with both TOM2 bits; TOP_MEM2 kept to bits 23-47.
TEST(tom2IsReadWhenSyscfgForcesWriteBack) {
    freshCore();
    *slot(MSR_AMD64_SYSCFG) = SYSCFG_TOM2_ENABLED | SYSCFG_TOM2_FORCE_WB;
    *slot(MSR_K8_TOP_MEM2) = 0x1000880000fff;
    mtrrRead(&state, &AMD, &OPS, startLog(), false);
    CHECK_EQUAL(state.tom2, 0x880000000u);

    freshCore();
    *slot(MSR_AMD64_SYSCFG) = SYSCFG_TOM2_ENABLED;
    *slot(MSR_K8_TOP_MEM2) = 0x880000000;
    mtrrRead(&state, &AMD, &OPS, startLog(), false);
    CHECK_EQUAL(state.tom2, 0u);

    freshCore();
    *slot(MSR_AMD64_SYSCFG) = SYSCFG_TOM2_ENABLED | SYSCFG_TOM2_FORCE_WB;
    *slot(MSR_K8_TOP_MEM2) = 0x880000000;
    mtrrRead(&state, &INTEL, &OPS, startLog(), false);
    CHECK_EQUAL(state.tom2, 0u);
    struct MtrrCpu older = AMD;
    older.family = 0xe;
    mtrrRead(&state, &older, &OPS, startLog(), false);
    CHECK_EQUAL(state.tom2, 0u);
}

// print_mtrr_state's lines, word for word: runs of one type merged, Linux's widths (5 hex digits for a 40-bit
// machine's high half), "uncachable" as Linux spells it.
TEST(mtrrDebugPrintsLinuxsLines) {
    freshCore();
    *slot(MSR_AMD64_SYSCFG) = SYSCFG_TOM2_ENABLED | SYSCFG_TOM2_FORCE_WB;
    *slot(MSR_K8_TOP_MEM2) = 0x880000000;
    struct Log *log = startLog();
    mtrrRead(&state, &AMD, &OPS, log, true);
    CHECK(logged(
        "] MTRR default type: write-back\n" "[    0.000000] MTRR fixed ranges enabled:\n" "[    0.000000]   " "00000-" "9FFFF " "write-back\n" "[    " "0." "000000" "]   " "A0000-" "BFFFF " "uncach" "able\n" "[    0.000000]   C0000-DFFFF write-protect\n" "[    0.000000]   E0000-FFFFF uncachable\n" "[    0.000000] MTRR variable ranges enabled:\n" "[    0.000000]   0 base 0000080000000 mask 000FF80000000 uncachable\n" "[    0.000000]   1 disabled\n" "[    0.000000] TOM2: 0000000880000000 aka 34816M\n"));

    freshCore();
    *slot(MSR_MTRR_DEF_TYPE) = MTRR_DEF_TYPE_E | 3;
    startLog();
    mtrrRead(&state, &INTEL, &OPS, log, true);
    CHECK(logged("] MTRR default type: ?\n"));
    CHECK(logged("] MTRR fixed ranges disabled:\n"));
    CHECK(!logged("TOM2"));
}

// mtrr_state_warn: a line for each kind changed, then Linux's two notes; nothing when no core differed.
TEST(differencesAreWarnedOfInLinuxsWords) {
    mtrrWarn(startLog(), MTRR_CHANGE_VARIABLE | MTRR_CHANGE_DEFTYPE);
    CHECK(!logged("fixed"));
    CHECK(logged(
        "] mtrr: your CPUs had inconsistent variable MTRR settings\n" "[    0.000000] mtrr: your CPUs had " "incons" "i" "s" "t" "e" "nt " "MTRR" "defT" "ype " "sett" "ings" "\n" "[  " "  " "0." "000" "000" "] " "mtr" "r: " "probably your BIOS " "does not setup all " "CPUs.\n" "[    " "0.000000] " "mtrr: " "corrected " "configuration" ".\n"));
    mtrrWarn(startLog(), MTRR_CHANGE_FIXED);
    CHECK(logged("] mtrr: your CPUs had inconsistent fixed MTRR settings\n"));
    mtrrWarn(startLog(), 0);
    CHECK_EQUAL(collected.text, "");
}

static int errorCount;

static void countError(void *, const char *, va_list) {
    errorCount++;
}

static void ignore(void *, const char *, va_list) {}

// Linux's mtrr_param_setup: "debug" only; any other value, or none, is -EINVAL.
TEST(mtrrTakesOnlyDebug) {
    const struct SettingsReport counting = {.error = countError, .notice = ignore};
    struct SettingsUnknown unknown;
    errorCount = 0;
    settingsApply("mtrr=debug", &mtrrSettings, 1, &counting, &unknown);
    CHECK(mtrrConfig.debug);
    CHECK_EQUAL(errorCount, 0);
    mtrrConfig.debug = false;
    settingsApply("mtrr=verbose mtrr mtrr=debugger", &mtrrSettings, 1, &counting, &unknown);
    CHECK(!mtrrConfig.debug);
    CHECK_EQUAL(errorCount, 3);
}
