#include "mm/tlb.h"

#include "arch/paging.h"
#include "arch/preempt.h"
#include "log/log.h"

#include <stddef.h>

static bool pcidOff;
static bool invpcidOff;

static const struct Setting TLB_SETTINGS[] = {
    {.name = "nopcid", .type = SETTING_BOOL, .variable = &pcidOff},
    {.name = "noinvpcid", .type = SETTING_BOOL, .variable = &invpcidOff},
};
const struct SettingsTable tlbSettings = SETTINGS_TABLE(TLB_SETTINGS);

// A flush as each core runs it.
struct TlbFlush {
    const struct TlbOps *ops;
    uint64_t start;
    uint64_t pages;
};

static void flushHere(void *argument) {
    const struct TlbFlush *flush = argument;
    if (flush->pages > TLB_SINGLE_PAGE_FLUSH_CEILING) {
        flush->ops->flushAll(flush->ops->context);
        return;
    }
    for (uint64_t page = 0; page < flush->pages; page++) {
        flush->ops->flushPage(flush->ops->context, flush->start + page * PAGE_SIZE);
    }
}

// 4 KiB steps only: a 2 MiB step flushes only the first page of each 2 MiB, which FreeBSD found corrupting memory
// where a range held small pages (docs/research/TLB.md).
static void broadcast(const struct TlbOps *ops, uint64_t start, uint64_t pages) {
    if (pages > TLB_SINGLE_PAGE_FLUSH_CEILING) {
        ops->broadcastAll(ops->context);
    } else {
        for (uint64_t done = 0; done < pages;) {
            uint64_t piece = pages - done < ops->broadcastMost ? pages - done : ops->broadcastMost;
            ops->broadcastPages(ops->context, start + done * PAGE_SIZE, piece);
            done += piece;
        }
    }
    ops->broadcastWait(ops->context);
}

static bool flushEverywhere(const struct TlbOps *ops, uint64_t start, uint64_t pages) {
    if (ops->broadcastMost != 0) {
        broadcast(ops, start, pages);
        return true;
    }
    struct TlbFlush flush = {.ops = ops, .start = start, .pages = pages};
    flushHere(&flush);
    return ops->runOnOthers == nullptr || ops->runOnOthers(ops->context, flushHere, &flush);
}

// Preemption off, as Linux's on_each_cpu and its INVLPGBs: a thread moved between its own flush and the others' would
// leave its new core out, and a TLBSYNC waits only for its own core's broadcasts.
bool tlbTryFlushKernelRange(const struct TlbOps *ops, uint64_t start, uint64_t size) {
    uint64_t pages = size / PAGE_SIZE + (size % PAGE_SIZE != 0);
    if (pages == 0) {
        return true;
    }
    preemptDisable();
    bool reached = flushEverywhere(ops, start, pages);
    preemptEnable();
    return reached;
}

void tlbFlushKernelRange(const struct TlbOps *ops, uint64_t start, uint64_t size) {
    if (!tlbTryFlushKernelRange(ops, start, size)) {
        ops->unreached(ops->context, start, size);
    }
}

// Linux's bsp_init_amd: Zen 2 is family 0x17's models 0x30-0x4f, 0x60-0x7f, 0x90-0x91, 0xa0-0xaf.
static bool isZen2(struct TlbCpu cpu) {
    unsigned model = cpu.model;
    return cpu.family == 0x17 && ((model >= 0x30 && model <= 0x4f) || (model >= 0x60 && model <= 0x7f) ||
                                  (model >= 0x90 && model <= 0x91) || (model >= 0xa0 && model <= 0xaf));
}

// Zen 5 is family 0x1a's models 0x00-0x2f, 0x40-0x4f, 0x60-0x7f, 0xd0-0xd7.
static bool isZen5(struct TlbCpu cpu) {
    unsigned model = cpu.model;
    return cpu.family == 0x1a && (model <= 0x2f || (model >= 0x40 && model <= 0x4f) ||
                                  (model >= 0x60 && model <= 0x7f) || (model >= 0xd0 && model <= 0xd7));
}

// Linux's invlpg_miss_ids: family 6's models, and the microcode from which each is fixed.
static const struct {
    unsigned model;
    uint32_t fixedMicrocode;
} INVLPG_MISSES[] = {
    // Alder Lake, its laptops', its small cores alone; Raptor Lake, P, S.
    {.model = 0x97, .fixedMicrocode = 0x2e},   {.model = 0x9a, .fixedMicrocode = 0x42c},
    {.model = 0xbe, .fixedMicrocode = 0x11},   {.model = 0xb7, .fixedMicrocode = 0x118},
    {.model = 0xba, .fixedMicrocode = 0x4117}, {.model = 0xbf, .fixedMicrocode = 0x2e},
};

static bool invlpgMissesGlobals(struct TlbCpu cpu) {
    if (!cpu.intel || cpu.family != 6) {
        return false;
    }
    for (size_t index = 0; index < sizeof(INVLPG_MISSES) / sizeof(INVLPG_MISSES[0]); index++) {
        if (INVLPG_MISSES[index].model == cpu.model) {
            return cpu.microcode < INVLPG_MISSES[index].fixedMicrocode;
        }
    }
    return false;
}

struct TlbPcid tlbPcidFor(struct Log *log, struct TlbCpu cpu) {
    if (cpu.pcid && pcidOff) {
        logWriteTo(log, LOG_INFO, "nopcid: PCID feature disabled");
    }
    if (cpu.invpcid && invpcidOff) {
        logWriteTo(log, LOG_INFO, "noinvpcid: INVPCID feature disabled");
    }
    bool pcid = cpu.pcid && !pcidOff;
    if (pcid && invlpgMissesGlobals(cpu)) {
        logWriteTo(log, LOG_INFO, "Incomplete global flushes, disabling PCID");
        pcid = false;
    }
    return (struct TlbPcid){.pcid = pcid && cpu.globalPages, .invpcid = cpu.invpcid && !invpcidOff};
}

struct TlbBroadcast tlbBroadcastFor(struct TlbCpu cpu) {
    if (!cpu.invlpgb || (cpu.amd && isZen2(cpu))) {
        return (struct TlbBroadcast){};
    }
    return (struct TlbBroadcast){
        .mostPages = (uint32_t)cpu.invlpgbCount + 1,
        .syncTwice = cpu.amd && isZen5(cpu) && !cpu.tlbsyncFixed,
    };
}
