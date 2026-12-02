// How many cores the kernel makes room for and starts, from the loader's count and Linux's nosmp, maxcpus= and
// nr_cpus= (kernel/smp.c; docs/architecture/smp.md). Pure but for the kernel's settings and counts below.
#pragma once

#include "log/log.h"
#include "settings/settings.h"

#include <stddef.h>

// Linux's NR_CPUS at its x86-64 most (CONFIG_MAXSMP): past it further cores are ignored. Room grows with the cores
// found, not with this.
static constexpr unsigned SMP_MOST_CORES = 8192;

struct SmpConfig {
    // Linux's setup_max_cpus: the most cores started, the boot core included; nosmp and maxcpus=0 set it to 0, the
    // boot core alone. Linux's default is NR_CPUS.
    int maxCpus;
    // Linux's nr_cpus: the most cores there can ever be, taken only when 0 < nr_cpus < the cores found.
    int nrCpus;
};

struct SmpCounts {
    // Linux's nr_cpu_ids: the cores per-core room is made for, numbered 0 (the boot core) to possible - 1.
    unsigned possible;
    // The cores run: the boot core and the first others, up to maxcpus.
    unsigned started;
    // The loader started more than possible, the rest ignored.
    bool limited;
};

struct SmpCounts smpCount(size_t loaderCores, const struct SmpConfig *settings);

// Linux's lines for counts: "CPU topo: CPU limit of %d reached. Ignoring further CPUs" when limited, and
// setup_percpu's NR_CPUS line.
void smpCountLog(struct Log *log, const struct SmpCounts *counts);

// The kernel's settings (nosmp, maxcpus, nr_cpus) and the counts smpCountCores set from them, read-only after init.
extern struct SmpConfig smpConfig;
extern const struct SettingsTable smpSettings;
extern struct SmpCounts smpCores;

// Sets smpCores from the loader's count and the settings, once settings are applied and before any per-core room is
// made; logs them, and why the loader's list was refused when it was (refusal, else nullptr).
void smpCountCores(size_t loaderCores, const char *refusal);
