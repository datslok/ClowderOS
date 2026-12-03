#include "smp/cores.h"
#include "test.h"

// Linux's defaults: setup_max_cpus is NR_CPUS, nr_cpus leaves nr_cpu_ids as found (kernel/smp.c).
static struct SmpConfig defaults(void) {
    return (struct SmpConfig){.maxCpus = SMP_MOST_CORES, .nrCpus = 0};
}

TEST(everyCoreTheLoaderStartedRuns) {
    struct SmpConfig settings = defaults();
    struct SmpCounts counts = smpCount(4, &settings);
    CHECK_EQUAL(counts.possible, 4u);
    CHECK_EQUAL(counts.started, 4u);
    CHECK(!counts.limited);
}

// A loader that started none past the boot core, or gave no list, still leaves the boot core.
TEST(theBootCoreAlwaysCounts) {
    struct SmpConfig settings = defaults();
    struct SmpCounts counts = smpCount(0, &settings);
    CHECK_EQUAL(counts.possible, 1u);
    CHECK_EQUAL(counts.started, 1u);
}

// nosmp and maxcpus=0 set the same setup_max_cpus to 0: the boot core alone, room kept for the rest (Linux's
// nr_cpu_ids is not lowered by either).
TEST(maxcpusZeroRunsTheBootCoreAlone) {
    struct SmpConfig settings = defaults();
    settings.maxCpus = 0;
    struct SmpCounts counts = smpCount(4, &settings);
    CHECK_EQUAL(counts.possible, 4u);
    CHECK_EQUAL(counts.started, 1u);
}

// maxcpus counts the boot core: maxcpus=2 is it and one more.
TEST(maxcpusCountsTheBootCore) {
    struct SmpConfig settings = defaults();
    settings.maxCpus = 2;
    struct SmpCounts counts = smpCount(4, &settings);
    CHECK_EQUAL(counts.possible, 4u);
    CHECK_EQUAL(counts.started, 2u);
    settings.maxCpus = 9;
    CHECK_EQUAL(smpCount(4, &settings).started, 4u);
}

// nr_cpus lowers the cores there can ever be, and so the ones started; the rest are ignored, as Linux's "CPU limit of
// %d reached".
TEST(nrCpusLowersThePossibleCores) {
    struct SmpConfig settings = defaults();
    settings.nrCpus = 2;
    struct SmpCounts counts = smpCount(4, &settings);
    CHECK_EQUAL(counts.possible, 2u);
    CHECK_EQUAL(counts.started, 2u);
    CHECK(counts.limited);
}

// Linux's nrcpus takes only 0 < nr_cpus < nr_cpu_ids: 0 and a count past the cores change nothing.
TEST(nrCpusZeroOrPastTheCoresChangesNothing) {
    struct SmpConfig settings = defaults();
    settings.nrCpus = 4;
    struct SmpCounts counts = smpCount(4, &settings);
    CHECK_EQUAL(counts.possible, 4u);
    CHECK(!counts.limited);
    settings.nrCpus = 0;
    CHECK_EQUAL(smpCount(4, &settings).possible, 4u);
}

// Past NR_CPUS the further cores are ignored.
TEST(theMostCoresIsLinuxsNrCpus) {
    struct SmpConfig settings = defaults();
    struct SmpCounts counts = smpCount(SMP_MOST_CORES + 5, &settings);
    CHECK_EQUAL(counts.possible, SMP_MOST_CORES);
    CHECK_EQUAL(counts.started, SMP_MOST_CORES);
    CHECK(counts.limited);
}

TEST(bothSettingsTogether) {
    struct SmpConfig settings = {.maxCpus = 3, .nrCpus = 2};
    struct SmpCounts counts = smpCount(8, &settings);
    CHECK_EQUAL(counts.possible, 2u);
    CHECK_EQUAL(counts.started, 2u);
}

// Linux's smp_set_init_udelay: no wait after INIT on Intel from the Pentium Pro (every x86-64 Intel is family 6 or
// 0xf), AMD from family 0xf, Hygon from 0x18; the MP spec's 10 ms on anything else.
TEST(modernCpusWaitNothingAfterInit) {
    CHECK_EQUAL(smpInitDelayUs(CPU_VENDOR_INTEL, 6, -1), 0u);
    CHECK_EQUAL(smpInitDelayUs(CPU_VENDOR_INTEL, 0xf, -1), 0u);
    CHECK_EQUAL(smpInitDelayUs(CPU_VENDOR_INTEL, 0x13, -1), 0u);
    CHECK_EQUAL(smpInitDelayUs(CPU_VENDOR_AMD, 0xf, -1), 0u);
    CHECK_EQUAL(smpInitDelayUs(CPU_VENDOR_AMD, 0x19, -1), 0u);
    CHECK_EQUAL(smpInitDelayUs(CPU_VENDOR_HYGON, 0x18, -1), 0u);
}

TEST(olderOrUnknownCpusWaitTenMilliseconds) {
    CHECK_EQUAL(smpInitDelayUs(CPU_VENDOR_INTEL, 5, -1), 10'000u);
    CHECK_EQUAL(smpInitDelayUs(CPU_VENDOR_AMD, 0xe, -1), 10'000u);
    CHECK_EQUAL(smpInitDelayUs(CPU_VENDOR_HYGON, 0x17, -1), 10'000u);
    CHECK_EQUAL(smpInitDelayUs(CPU_VENDOR_OTHER, 6, -1), 10'000u);
}

// cpu_init_udelay= wins whatever the CPU, 0 included.
TEST(theSettingOverridesTheCpu) {
    CHECK_EQUAL(smpInitDelayUs(CPU_VENDOR_INTEL, 6, 500), 500u);
    CHECK_EQUAL(smpInitDelayUs(CPU_VENDOR_OTHER, 6, 0), 0u);
}
