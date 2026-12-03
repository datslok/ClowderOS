// The MTRRs, each core's memory types by physical range (docs/research/MTRR.md), as Linux's
// arch/x86/kernel/cpu/mtrr: the boot core's read once, then copied onto each core as it starts, only what differs,
// so every core caches each range alike; a core's differences are warned of once all have started. Pure over
// MtrrOps, so the tests run it on fake MSRs. Cost: once a core at its start, about 30 MSR reads and two cache
// flushes; nothing after.
#pragma once

#include "arch/cpu.h"
#include "log/log.h"
#include "settings/settings.h"

#include <stdint.h>

// The registers (Intel SDM vol. 3 section 12.11, Linux's msr-index.h): the capabilities, the default type, variable
// pair i's base at 0x200 + 2i and its mask after it, the 11 fixed ones below 1 MiB.
static constexpr uint32_t MSR_MTRR_CAP = 0xfe;
static constexpr uint32_t MSR_MTRR_DEF_TYPE = 0x2ff;
static constexpr uint32_t MSR_MTRR_PHYS_BASE0 = 0x200;
static constexpr uint32_t MSR_MTRR_FIX_64K_00000 = 0x250;
static constexpr uint32_t MSR_MTRR_FIX_16K_80000 = 0x258;
static constexpr uint32_t MSR_MTRR_FIX_4K_C0000 = 0x268;
// AMD's SYSCFG; its MtrrFixDramModEn bit, which firmware should clear once the fixed ranges are set; its TOM2 bits,
// memory from 4 GiB up to TOP_MEM2 forced write-back.
static constexpr uint32_t MSR_AMD64_SYSCFG = 0xc0010010;
static constexpr uint64_t SYSCFG_MTRR_FIX_DRAM_MODIFY = 1ull << 19;
static constexpr uint64_t SYSCFG_TOM2_ENABLED = 1ull << 21;
static constexpr uint64_t SYSCFG_TOM2_FORCE_WB = 1ull << 22;
static constexpr uint32_t MSR_K8_TOP_MEM2 = 0xc001001d;

// MTRRcap: the variable pairs' count, fixed ranges there. MTRRdefType: the type, fixed ranges on (FE), all on (E).
static constexpr uint64_t MTRR_CAP_VCNT = 0xff;
static constexpr uint64_t MTRR_CAP_FIX = 1ull << 8;
static constexpr uint64_t MTRR_DEF_TYPE_TYPE = 0xff;
static constexpr uint64_t MTRR_DEF_TYPE_FE = 1ull << 10;
static constexpr uint64_t MTRR_DEF_TYPE_E = 1ull << 11;
static constexpr unsigned MTRR_STATE_SHIFT = 10;
// A variable base's type and reserved bits; a mask's reserved bits and its valid bit.
static constexpr uint64_t MTRR_PHYSBASE_TYPE = 0xff;
static constexpr uint64_t MTRR_PHYSBASE_RSVD = 0xf00;
static constexpr uint64_t MTRR_PHYSMASK_RSVD = 0x7ff;
static constexpr uint64_t MTRR_PHYSMASK_V = 1ull << 11;

// Linux's MTRR_MAX_VAR_RANGES; the fixed MSRs, 1 of 64 KiB ranges, 2 of 16 KiB, 8 of 4 KiB, each holding 8 types.
static constexpr unsigned MTRR_VARIABLE_MOST = 256;
static constexpr unsigned MTRR_FIXED_COUNT = 11;

// What a core's copy changed, Linux's MTRR_CHANGE_MASK_*.
enum : unsigned {
    MTRR_CHANGE_FIXED = 0x01,
    MTRR_CHANGE_VARIABLE = 0x02,
    MTRR_CHANGE_DEFTYPE = 0x04,
};

struct MtrrRange {
    uint64_t base;
    uint64_t mask;
};

// The boot core's MTRRs, as Linux's mtrr_state.
struct MtrrState {
    // In use: the boot core has MTRRs and firmware turned them on (MTRRdefType's E); else no core's are touched.
    bool used;
    uint8_t defaultType;
    // MTRRdefType's E and FE shifted down, Linux's enabled: bit 1 all on, bit 0 the fixed ranges on.
    uint8_t enabled;
    bool haveFixed;
    unsigned variableCount;
    uint64_t fixed[MTRR_FIXED_COUNT];
    struct MtrrRange variable[MTRR_VARIABLE_MOST];
    // The CPU's physical address width; the bits above it in a base or mask, ignored when comparing (Linux's
    // phys_hi_rsvd, here as a 64-bit mask).
    unsigned physicalBits;
    uint64_t reservedAbove;
    // AMD's TOP_MEM2 when SYSCFG forces memory above 4 GiB to write-back, else 0 (Linux's mtrr_tom2).
    uint64_t tom2;
};

// The core the MTRRs are read or written on: what CPUID says of it, and its number for the lines.
struct MtrrCpu {
    bool hasMtrr;
    enum CpuVendor vendor;
    unsigned family;
    unsigned physicalBits;
    unsigned core;
};

// The core's MSRs, and Linux's cache_disable and cache_enable around the copy: cachesOff turns CR0's CD on (NW off),
// flushes the caches unless the CPU snoops itself, turns CR4's PGE off and flushes the TLB; flushCaches the caches
// again (unless it snoops itself); flushTlb the TLB; cachesOn turns CD off and puts CR4 back.
struct MtrrOps {
    uint64_t (*read)(void *context, uint32_t msr);
    void (*write)(void *context, uint32_t msr, uint64_t value);
    void (*cachesOff)(void *context);
    void (*flushCaches)(void *context);
    void (*flushTlb)(void *context);
    void (*cachesOn)(void *context);
    void *context;
};

// mtrr=debug, Linux's mtrr_debug: the boot core's MTRRs printed as read.
struct MtrrConfig {
    bool debug;
};
extern struct MtrrConfig mtrrConfig;
extern const struct SettingsTable mtrrSettings;

// Linux's mtrr_bp_init and get_mtrr_state on the boot core: the capabilities, each variable pair, the fixed ranges
// (AMD's SYSCFG bit cleared first), the default type, AMD's TOP_MEM2; printed with debug. Without MTRRs, or with E
// clear, logs Linux's "MTRRs disabled (not available)" or "MTRRs disabled by BIOS", and state->used is false.
void mtrrRead(struct MtrrState *state, const struct MtrrCpu *cpu, const struct MtrrOps *ops, struct Log *log,
              bool debug);

// Linux's cache_cpu_init's MTRR half on a core, interrupts off: caches off, the MTRRs off, each pair, the fixed
// ranges and the default type compared with state's and written only where they differ, reserved bits ignored, then
// all back on. Returns what changed (MTRR_CHANGE_*); 0 and nothing touched when state is not used.
unsigned mtrrSync(const struct MtrrState *state, const struct MtrrCpu *cpu, const struct MtrrOps *ops, struct Log *log);

// Linux's mtrr_state_warn once every core has copied: a line for each kind any core changed, then that firmware
// probably set up only some cores and that it was corrected. Nothing when changes is 0.
void mtrrWarn(struct Log *log, unsigned changes);
