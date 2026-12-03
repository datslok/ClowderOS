#define LOG_PREFIX "smp: "

#include "smp/cores.h"

#include "arch/sections.h"
#include "lib/format.h"
#include "lib/sort.h"

#include <stdint.h>

struct SmpConfig smpConfig = {.maxCpus = SMP_MOST_CORES, .nrCpus = 0, .cpuInitUdelay = -1};

// The MP spec 1.4's example (Linux's UDELAY_10MS_LEGACY).
static constexpr uint32_t LEGACY_INIT_DELAY_US = 10'000;
RO_AFTER_INIT struct SmpCounts smpCores = {.possible = 1, .started = 1};

// Linux's nosmp is setup_max_cpus = 0, as maxcpus=0; the last word wins, as Linux's early params. Linux's
// arch_disable_smp_support also turns the IOAPIC off on x86; ours keeps it, as one core still takes its devices'
// interrupts through it (Linux has noapic for turning it off).
static const struct Setting SMP_SETTINGS[] = {
    {.name = "nosmp", .type = SETTING_PRESET, .variable = &smpConfig.maxCpus, .preset = 0},
    {.name = "maxcpus", .type = SETTING_INTEGER, .variable = &smpConfig.maxCpus, .maximum = INT32_MAX},
    {.name = "nr_cpus", .type = SETTING_INTEGER, .variable = &smpConfig.nrCpus, .maximum = INT32_MAX},
    {.name = "cpu_init_udelay", .type = SETTING_INTEGER, .variable = &smpConfig.cpuInitUdelay, .maximum = INT32_MAX},
};
const struct SettingsTable smpSettings = SETTINGS_TABLE(SMP_SETTINGS);

uint32_t smpInitDelayUs(enum CpuVendor vendor, unsigned family, int setting) {
    if (setting >= 0) {
        return (uint32_t)setting;
    }
    bool modern = (vendor == CPU_VENDOR_INTEL && family >= 6) || (vendor == CPU_VENDOR_AMD && family >= 0xf) ||
                  (vendor == CPU_VENDOR_HYGON && family >= 0x18);
    return modern ? 0 : LEGACY_INIT_DELAY_US;
}

struct SmpCounts smpCount(size_t loaderCores, const struct SmpConfig *settings) {
    size_t found = loaderCores == 0 ? 1 : loaderCores;
    unsigned possible = found > SMP_MOST_CORES ? SMP_MOST_CORES : (unsigned)found;
    if (settings->nrCpus > 0 && (unsigned)settings->nrCpus < possible) {
        possible = (unsigned)settings->nrCpus;
    }
    unsigned started = settings->maxCpus <= 0 ? 1 : (unsigned)settings->maxCpus;
    return (struct SmpCounts){
        .possible = possible,
        .started = started < possible ? started : possible,
        .limited = found > possible,
    };
}

void smpCountLog(struct Log *log, const struct SmpCounts *counts) {
    if (counts->limited) {
        logWriteTo(log, LOG_WARNING, "CPU topo: CPU limit of %u reached. Ignoring further CPUs", counts->possible);
    }
    // nr_cpumask_bits is nr_cpu_ids with Linux's off-stack masks (CONFIG_CPUMASK_OFFSTACK, set by MAXSMP); one node.
    logWriteTo(log, LOG_INFO, "setup_percpu: NR_CPUS:%u nr_cpumask_bits:%u nr_cpu_ids:%u nr_node_ids:1", SMP_MOST_CORES,
               counts->possible, counts->possible);
}

static unsigned digits(unsigned value) {
    unsigned count = 1;
    for (; value >= 10; value /= 10) {
        count++;
    }
    return count;
}

// Linux's printk record holds the line to its end, about 1 KiB; ours wraps past a console row's 100 columns, under
// the first line's numbers.
static constexpr size_t ANNOUNCE_WRAP = 100;

void smpLogBroughtUp(struct Log *log, unsigned possible, const unsigned online[], size_t count) {
    if (count > 0) {
        logWriteTo(log, LOG_INFO, "smpboot: x86: Booting SMP configuration:");
        // announce_cpu's widths: one node, so the node's column is 2 wide; the CPUs' one more than possible's digits,
        // the boot CPU's place left blank.
        int width = (int)digits(possible) + 1;
        char line[ANNOUNCE_WRAP + 32];
        size_t indent = formatText(line, sizeof(line), ".... node %*s#%d, CPUs:  %*s", 1, " ", 0, width + 1, " ");
        size_t length = indent;
        for (size_t index = 0; index < count; index++) {
            if (length + (size_t)width + 1 > ANNOUNCE_WRAP && length > indent) {
                logWriteTo(log, LOG_INFO, "%s", line);
                length = formatText(line, sizeof(line), "%*s", (int)indent, " ");
            }
            unsigned number = online[index];
            length +=
                formatText(line + length, sizeof(line) - length, "%*s#%u", width - (int)digits(number), " ", number);
        }
        logWriteTo(log, LOG_INFO, "%s", line);
    }
    size_t cpus = count + 1;
    logWriteTo(log, LOG_INFO, "smp: Brought up 1 node, %zu CPU%s", cpus, cpus == 1 ? "" : "s");
}

static int compareIds(const void *left, const void *right) {
    uint32_t a = *(const uint32_t *)left;
    uint32_t b = *(const uint32_t *)right;
    return (a > b) - (a < b);
}

size_t smpCompareCores(struct Log *log, uint32_t madtIds[], size_t madtCount, uint32_t loaderIds[],
                       size_t loaderCount) {
    sort(madtIds, madtCount, sizeof(madtIds[0]), compareIds);
    sort(loaderIds, loaderCount, sizeof(loaderIds[0]), compareIds);
    size_t differ = 0;
    size_t inMadt = 0;
    size_t inLoader = 0;
    while (inMadt < madtCount || inLoader < loaderCount) {
        bool madtFirst = inLoader == loaderCount || (inMadt < madtCount && madtIds[inMadt] < loaderIds[inLoader]);
        bool loaderFirst = inMadt == madtCount || (inLoader < loaderCount && loaderIds[inLoader] < madtIds[inMadt]);
        if (madtFirst) {
            logWriteTo(log, LOG_WARNING, "smp: APIC ID %#x is in the MADT, but the loader did not start it",
                       (unsigned)madtIds[inMadt++]);
            differ++;
        } else if (loaderFirst) {
            logWriteTo(log, LOG_WARNING, "smp: APIC ID %#x was started by the loader, but is not in the MADT",
                       (unsigned)loaderIds[inLoader++]);
            differ++;
        } else {
            inMadt++;
            inLoader++;
        }
    }
    return differ;
}

void smpCountCores(size_t loaderCores, const char *refusal) {
    if (refusal != nullptr) {
        logWarning("only the boot core: %s", refusal);
    }
    smpCores = smpCount(loaderCores, &smpConfig);
    smpCountLog(&kernelLog, &smpCores);
}
