#include "mm/tlb.h"

#include "arch/paging.h"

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

bool tlbTryFlushKernelRange(const struct TlbOps *ops, uint64_t start, uint64_t size) {
    uint64_t pages = size / PAGE_SIZE + (size % PAGE_SIZE != 0);
    if (pages == 0) {
        return true;
    }
    if (ops->broadcastMost != 0) {
        broadcast(ops, start, pages);
        return true;
    }
    struct TlbFlush flush = {.ops = ops, .start = start, .pages = pages};
    flushHere(&flush);
    return ops->runOnOthers == nullptr || ops->runOnOthers(ops->context, flushHere, &flush);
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

struct TlbBroadcast tlbBroadcastFor(struct TlbCpu cpu) {
    if (!cpu.invlpgb || (cpu.amd && isZen2(cpu))) {
        return (struct TlbBroadcast){};
    }
    return (struct TlbBroadcast){
        .mostPages = (uint32_t)cpu.invlpgbCount + 1,
        .syncTwice = cpu.amd && isZen5(cpu) && !cpu.tlbsyncFixed,
    };
}
