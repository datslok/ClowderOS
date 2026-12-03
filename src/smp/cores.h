// How many cores the kernel makes room for and starts, from the loader's count and Linux's nosmp, maxcpus= and
// nr_cpus= (kernel/smp.c; docs/architecture/smp.md). Pure but for the kernel's settings and counts below.
#pragma once

#include "arch/cpu.h"
#include "log/log.h"
#include "settings/settings.h"

#include <stddef.h>
#include <stdint.h>

// Linux's NR_CPUS at its x86-64 most (CONFIG_MAXSMP): past it further cores are ignored. Room grows with the cores
// found, not with this.
static constexpr unsigned SMP_MOST_CORES = 8192;

struct SmpConfig {
    // Linux's setup_max_cpus: the most cores started, the boot core included; nosmp and maxcpus=0 set it to 0, the
    // boot core alone. Linux's default is NR_CPUS.
    int maxCpus;
    // Linux's nr_cpus: the most cores there can ever be, taken only when 0 < nr_cpus < the cores found.
    int nrCpus;
    // Linux's cpu_init_udelay: the wait after INIT in us, whatever the CPU; -1 when not set.
    int cpuInitUdelay;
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

// Linux's lines once the cores are up: x86's announce_cpu for each core in online (count of them, the boot core not
// among them), its columns as wide as possible's digits, then smp_init's "Brought up 1 node, N CPUs".
void smpLogBroughtUp(struct Log *log, unsigned possible, const unsigned online[], size_t count);

// The MADT's enabled cores against those the loader started, by APIC ID: both arrays sorted in place, then walked
// together, each ID on one only logged. Returns how many differ.
size_t smpCompareCores(struct Log *log, uint32_t madtIds[], size_t madtCount, uint32_t loaderIds[], size_t loaderCount);

// Linux's smp_set_init_udelay: the setting when set; else 0 on Intel from the Pentium Pro (every x86-64 Intel is
// family 6 or 0xf, so the model never matters), AMD from family 0xf, Hygon from 0x18, which "don't require that
// delay"; else the MP spec's 10 ms.
uint32_t smpInitDelayUs(enum CpuVendor vendor, unsigned family, int setting);

// The kernel's settings (nosmp, maxcpus, nr_cpus, cpu_init_udelay) and the counts smpCountCores set from them,
// read-only after init.
extern struct SmpConfig smpConfig;
extern const struct SettingsTable smpSettings;
extern struct SmpCounts smpCores;

// Sets smpCores from the loader's count and the settings, once settings are applied and before any per-core room is
// made; logs them, and why the loader's list was refused when it was (refusal, else nullptr).
void smpCountCores(size_t loaderCores, const char *refusal);
