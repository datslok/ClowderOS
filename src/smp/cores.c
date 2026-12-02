#define LOG_PREFIX "smp: "

#include "smp/cores.h"

#include "arch/sections.h"

#include <stdint.h>

struct SmpConfig smpConfig = {.maxCpus = SMP_MOST_CORES, .nrCpus = 0};
RO_AFTER_INIT struct SmpCounts smpCores = {.possible = 1, .started = 1};

// Linux's nosmp is setup_max_cpus = 0, as maxcpus=0; the last word wins, as Linux's early params. Linux's
// arch_disable_smp_support also turns the IOAPIC off on x86; ours keeps it, as one core still takes its devices'
// interrupts through it (Linux has noapic for turning it off).
static const struct Setting SMP_SETTINGS[] = {
    {.name = "nosmp", .type = SETTING_PRESET, .variable = &smpConfig.maxCpus, .preset = 0},
    {.name = "maxcpus", .type = SETTING_INTEGER, .variable = &smpConfig.maxCpus, .maximum = INT32_MAX},
    {.name = "nr_cpus", .type = SETTING_INTEGER, .variable = &smpConfig.nrCpus, .maximum = INT32_MAX},
};
const struct SettingsTable smpSettings = SETTINGS_TABLE(SMP_SETTINGS);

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

void smpCountCores(size_t loaderCores, const char *refusal) {
    if (refusal != nullptr) {
        logWarning("only the boot core: %s", refusal);
    }
    smpCores = smpCount(loaderCores, &smpConfig);
    smpCountLog(&kernelLog, &smpCores);
}
