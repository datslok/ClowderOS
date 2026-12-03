#include "mm/mtrr.h"

#include "lib/errno.h"
#include "lib/memory.h"

struct MtrrConfig mtrrConfig;

// Linux's mtrr_param_setup: "debug", nothing else.
static int setOption(void *variable, const char *value, size_t length) {
    struct MtrrConfig *config = variable;
    if (value == nullptr || length != 5 || memcmp(value, "debug", 5) != 0) {
        return -EINVAL;
    }
    config->debug = true;
    return 0;
}

static const struct Setting MTRR_SETTINGS[] = {
    {.name = "mtrr", .type = SETTING_HANDLER, .variable = &mtrrConfig, .handler = setOption},
};
const struct SettingsTable mtrrSettings = SETTINGS_TABLE(MTRR_SETTINGS);

// The fixed MSRs in Linux's fixed_range_blocks order: one of 64 KiB ranges, two of 16 KiB, eight of 4 KiB.
static uint32_t fixedMsr(unsigned index) {
    if (index == 0) {
        return MSR_MTRR_FIX_64K_00000;
    }
    if (index < 3) {
        return MSR_MTRR_FIX_16K_80000 + index - 1;
    }
    return MSR_MTRR_FIX_4K_C0000 + index - 3;
}

static uint32_t baseMsr(unsigned pair) {
    return MSR_MTRR_PHYS_BASE0 + 2 * pair;
}

// Linux's k8_check_syscfg_dram_mod_en, before the fixed ranges are read or written: AMD only (not Hygon), from
// family 0xf. Linux skips it as an SEV-SNP host, which this kernel never is.
static void clearFixDramModify(const struct MtrrCpu *cpu, const struct MtrrOps *ops, struct Log *log) {
    if (cpu->vendor != CPU_VENDOR_AMD || cpu->family < 0xf) {
        return;
    }
    uint64_t syscfg = ops->read(ops->context, MSR_AMD64_SYSCFG);
    if ((syscfg & SYSCFG_MTRR_FIX_DRAM_MODIFY) != 0) {
        logWriteTo(log, LOG_ERR,
                   "[Firmware Warn]: MTRR: CPU %u: SYSCFG[MtrrFixDramModEn] not cleared by BIOS, clearing this bit",
                   cpu->core);
        ops->write(ops->context, MSR_AMD64_SYSCFG, syscfg & ~SYSCFG_MTRR_FIX_DRAM_MODIFY);
    }
}

// Linux's amd_special_default_mtrr: AMD or Hygon from family 0xf with SYSCFG forcing memory above 4 GiB to
// write-back. Linux reads SYSCFG with rdmsr_safe here, for hypervisors that do not pass it through; plain until the
// kernel has safe reads (ROADMAP.md, phase 4), as Linux's own k8 check reads it plainly on the same CPUs.
static uint64_t readTom2(const struct MtrrCpu *cpu, const struct MtrrOps *ops) {
    bool amd = cpu->vendor == CPU_VENDOR_AMD || cpu->vendor == CPU_VENDOR_HYGON;
    if (!amd || cpu->family < 0xf) {
        return 0;
    }
    uint64_t both = SYSCFG_TOM2_ENABLED | SYSCFG_TOM2_FORCE_WB;
    if ((ops->read(ops->context, MSR_AMD64_SYSCFG) & both) != both) {
        return 0;
    }
    return ops->read(ops->context, MSR_K8_TOP_MEM2) & 0xffffff800000;
}

// Linux's mtrr_attrib_to_str, its spelling kept.
static const char *typeName(unsigned type) {
    static const char *const NAMES[] = {"uncachable",    "write-combining", "?",         "?",
                                        "write-through", "write-protect",   "write-back"};
    return type < sizeof(NAMES) / sizeof(NAMES[0]) ? NAMES[type] : "?";
}

// print_fixed's run of one type, from start to end: printed once a gap or another type ends it.
struct FixedRun {
    unsigned start;
    unsigned end;
    unsigned type;
};

static void printRun(struct Log *log, struct FixedRun *run) {
    if (run->end != 0) {
        logWriteTo(log, LOG_INFO, "  %05X-%05X %s", run->start, run->end - 1, typeName(run->type));
    }
    run->end = 0;
}

// One fixed MSR's 8 ranges of step bytes from base, one type a byte.
static void printFixed(struct Log *log, struct FixedRun *run, unsigned base, unsigned step, uint64_t types) {
    for (unsigned index = 0; index < 8; index++, base += step) {
        unsigned type = (types >> (8 * index)) & 0xff;
        if (run->end == base && run->type == type) {
            run->end = base + step;
            continue;
        }
        printRun(log, run);
        *run = (struct FixedRun){.start = base, .end = base + step, .type = type};
    }
}

// Linux's print_mtrr_state, word for word; the high half of an address in as many hex digits as the physical width
// needs past its low 20 bits of page number.
static void printState(const struct MtrrState *state, struct Log *log) {
    bool on = (state->enabled & (MTRR_DEF_TYPE_E >> MTRR_STATE_SHIFT)) != 0;
    bool fixedOn = on && (state->enabled & (MTRR_DEF_TYPE_FE >> MTRR_STATE_SHIFT)) != 0;
    logWriteTo(log, LOG_INFO, "MTRR default type: %s", typeName(state->defaultType));
    if (state->haveFixed) {
        logWriteTo(log, LOG_INFO, "MTRR fixed ranges %s:", fixedOn ? "enabled" : "disabled");
        struct FixedRun run = {};
        printFixed(log, &run, 0x00000, 0x10000, state->fixed[0]);
        for (unsigned index = 0; index < 2; index++) {
            printFixed(log, &run, 0x80000 + index * 0x20000, 0x04000, state->fixed[1 + index]);
        }
        for (unsigned index = 0; index < 8; index++) {
            printFixed(log, &run, 0xC0000 + index * 0x08000, 0x01000, state->fixed[3 + index]);
        }
        printRun(log, &run);
    }
    logWriteTo(log, LOG_INFO, "MTRR variable ranges %s:", on ? "enabled" : "disabled");
    int highWidth = ((int)state->physicalBits - 20 + 3) / 4;
    for (unsigned pair = 0; pair < state->variableCount; pair++) {
        const struct MtrrRange *range = &state->variable[pair];
        if ((range->mask & MTRR_PHYSMASK_V) == 0) {
            logWriteTo(log, LOG_INFO, "  %u disabled", pair);
            continue;
        }
        logWriteTo(log, LOG_INFO, "  %u base %0*X%05X000 mask %0*X%05X000 %s", pair, highWidth,
                   (unsigned)(range->base >> 32), (unsigned)(range->base & 0xffffffff) >> 12, highWidth,
                   (unsigned)(range->mask >> 32), (unsigned)(range->mask & 0xffffffff) >> 12,
                   typeName(range->base & MTRR_PHYSBASE_TYPE));
    }
    if (state->tom2 != 0) {
        logWriteTo(log, LOG_INFO, "TOM2: %016llx aka %lldM", (unsigned long long)state->tom2,
                   (long long)(state->tom2 >> 20));
    }
}

void mtrrRead(struct MtrrState *state, const struct MtrrCpu *cpu, const struct MtrrOps *ops, struct Log *log,
              bool debug) {
    *state = (struct MtrrState){.physicalBits = cpu->physicalBits};
    if (!cpu->hasMtrr) {
        logWriteTo(log, LOG_INFO, "MTRRs disabled (not available)");
        return;
    }
    state->reservedAbove = cpu->physicalBits >= 64 ? 0 : ~0ull << cpu->physicalBits;
    uint64_t cap = ops->read(ops->context, MSR_MTRR_CAP);
    state->variableCount = cap & MTRR_CAP_VCNT;
    state->haveFixed = (cap & MTRR_CAP_FIX) != 0;
    for (unsigned pair = 0; pair < state->variableCount; pair++) {
        state->variable[pair] = (struct MtrrRange){
            .base = ops->read(ops->context, baseMsr(pair)),
            .mask = ops->read(ops->context, baseMsr(pair) + 1),
        };
    }
    if (state->haveFixed) {
        clearFixDramModify(cpu, ops, log);
        for (unsigned index = 0; index < MTRR_FIXED_COUNT; index++) {
            state->fixed[index] = ops->read(ops->context, fixedMsr(index));
        }
    }
    uint64_t defType = ops->read(ops->context, MSR_MTRR_DEF_TYPE);
    state->defaultType = defType & MTRR_DEF_TYPE_TYPE;
    state->enabled = (defType & (MTRR_DEF_TYPE_E | MTRR_DEF_TYPE_FE)) >> MTRR_STATE_SHIFT;
    state->tom2 = readTom2(cpu, ops);
    if (debug) {
        printState(state, log);
    }
    state->used = (defType & MTRR_DEF_TYPE_E) != 0;
    if (!state->used) {
        logWriteTo(log, LOG_INFO, "MTRRs disabled by BIOS");
    }
}

// Writes msr when its value differs from wanted outside ignored: true when it did.
static bool setIfDifferent(const struct MtrrOps *ops, uint32_t msr, uint64_t wanted, uint64_t ignored) {
    if (((ops->read(ops->context, msr) ^ wanted) & ~ignored) == 0) {
        return false;
    }
    ops->write(ops->context, msr, wanted);
    return true;
}

// Linux's set_mtrr_state, the MTRRs off: each pair, then the fixed ranges; the default type to put back, in *defType.
static unsigned setState(const struct MtrrState *state, const struct MtrrCpu *cpu, const struct MtrrOps *ops,
                         struct Log *log, uint64_t *defType) {
    unsigned changes = 0;
    for (unsigned pair = 0; pair < state->variableCount; pair++) {
        const struct MtrrRange *range = &state->variable[pair];
        // Both compared before either counts, as Linux's set_mtrr_var_ranges writes each that differs.
        bool base = setIfDifferent(ops, baseMsr(pair), range->base, MTRR_PHYSBASE_RSVD | state->reservedAbove);
        bool mask = setIfDifferent(ops, baseMsr(pair) + 1, range->mask, MTRR_PHYSMASK_RSVD | state->reservedAbove);
        if (base || mask) {
            changes |= MTRR_CHANGE_VARIABLE;
        }
    }
    if (state->haveFixed) {
        clearFixDramModify(cpu, ops, log);
        for (unsigned index = 0; index < MTRR_FIXED_COUNT; index++) {
            if (setIfDifferent(ops, fixedMsr(index), state->fixed[index], 0)) {
                changes |= MTRR_CHANGE_FIXED;
            }
        }
    }
    uint64_t enableBits = MTRR_DEF_TYPE_E | MTRR_DEF_TYPE_FE;
    if ((*defType & MTRR_DEF_TYPE_TYPE) != state->defaultType ||
        (*defType & enableBits) >> MTRR_STATE_SHIFT != state->enabled) {
        *defType = (*defType & ~(MTRR_DEF_TYPE_TYPE | enableBits)) | state->defaultType |
                   (uint64_t)state->enabled << MTRR_STATE_SHIFT;
        changes |= MTRR_CHANGE_DEFTYPE;
    }
    return changes;
}

unsigned mtrrSync(const struct MtrrState *state, const struct MtrrCpu *cpu, const struct MtrrOps *ops,
                  struct Log *log) {
    if (!state->used) {
        return 0;
    }
    // cache_disable: the caches off and flushed, the TLB flushed, the MTRRs off (mtrr_disable clears the type too),
    // flushed again.
    ops->cachesOff(ops->context);
    uint64_t defType = ops->read(ops->context, MSR_MTRR_DEF_TYPE);
    ops->write(ops->context, MSR_MTRR_DEF_TYPE, defType & ~(MTRR_DEF_TYPE_TYPE | MTRR_DEF_TYPE_E | MTRR_DEF_TYPE_FE));
    ops->flushCaches(ops->context);
    unsigned changes = setState(state, cpu, ops, log, &defType);
    // cache_enable: the TLB flushed (the caches, off, hold nothing new), the MTRRs back on, the caches on.
    ops->flushTlb(ops->context);
    ops->write(ops->context, MSR_MTRR_DEF_TYPE, defType);
    ops->cachesOn(ops->context);
    return changes;
}

void mtrrWarn(struct Log *log, unsigned changes) {
    if (changes == 0) {
        return;
    }
    if ((changes & MTRR_CHANGE_FIXED) != 0) {
        logWriteTo(log, LOG_WARNING, "mtrr: your CPUs had inconsistent fixed MTRR settings");
    }
    if ((changes & MTRR_CHANGE_VARIABLE) != 0) {
        logWriteTo(log, LOG_WARNING, "mtrr: your CPUs had inconsistent variable MTRR settings");
    }
    if ((changes & MTRR_CHANGE_DEFTYPE) != 0) {
        logWriteTo(log, LOG_WARNING, "mtrr: your CPUs had inconsistent MTRRdefType settings");
    }
    logWriteTo(log, LOG_INFO, "mtrr: probably your BIOS does not setup all CPUs.");
    logWriteTo(log, LOG_INFO, "mtrr: corrected configuration.");
}
