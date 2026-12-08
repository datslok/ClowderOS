// Flushing the TLB on every core after kernel mappings change, as Linux's flush_tlb_kernel_range
// (docs/research/TLB.md): one invlpg a page up to a ceiling, the whole TLB above it, on this core and then on each
// other by the call-function interrupt; or, where AMD's INVLPGB is, on every core by broadcasts, then one TLBSYNC. A
// core may hold an entry for any mapped address, used or not, so every core flushes. The instructions and the call
// come through TlbOps, so the tests count them. Cost: nothing when idle; a flush one interrupt a core, none with
// INVLPGB.
#pragma once

#include "settings/settings.h"

#include <stdint.h>

// log/log.h's, not included: a file including this may set its LOG_PREFIX after.
struct Log;

// Linux's tlb_single_page_flush_ceiling: "large enough to cover the vast majority (at least 95%) of allocations", each
// single flush about 100 ns, so a flush costs at most about 3 µs before the whole TLB is cheaper.
static constexpr uint64_t TLB_SINGLE_PAGE_FLUSH_CEILING = 33;

struct TlbOps {
    // This core's TLB: invlpg, the one page's entries, global ones too; and every entry, global ones too.
    void (*flushPage)(void *context, uint64_t virtual);
    void (*flushAll)(void *context);
    // AMD's INVLPGB, every core's TLB: pages pages from virtual (1 to broadcastMost), global ones too; every entry.
    void (*broadcastPages)(void *context, uint64_t virtual, uint64_t pages);
    void (*broadcastAll)(void *context);
    // TLBSYNC: returns once this core's broadcasts have reached every core.
    void (*broadcastWait)(void *context);
    // The pages one broadcastPages takes at most; 0 without INVLPGB, when the call-function interrupt flushes.
    uint64_t broadcastMost;
    // run(argument) on every other online core, waited for: true once each has, or when there is none; false when
    // they cannot be asked (this core's interrupts are off). nullptr while one core runs.
    bool (*runOnOthers)(void *context, void (*run)(void *argument), void *argument);
    // Told of a flush that could not reach the other cores: the kernel panics, as a stale entry would reach whoever
    // has the page next.
    void (*unreached)(void *context, uint64_t start, uint64_t size);
    void *context;
};

// The pages of [start, start + size), start page-aligned, on every core: each by itself up to the ceiling, all above
// it. A huge page counts as its 4 KiB pages, as Linux's, so one goes to a whole flush. Others not reached go to
// unreached; this core is flushed whatever happens.
void tlbFlushKernelRange(const struct TlbOps *ops, uint64_t start, uint64_t size);

// As tlbFlushKernelRange, telling no one: false when the other cores could not be reached, so the caller waits.
bool tlbTryFlushKernelRange(const struct TlbOps *ops, uint64_t start, uint64_t size);

// What CPUID says of INVLPGB and PCID.
struct TlbCpu {
    bool amd;
    bool intel;
    unsigned family;
    unsigned model;
    // CPUID 0x80000008 EBX bit 3, and EDX[15:0]: the pages one INVLPGB flushes past its first.
    bool invlpgb;
    uint16_t invlpgbCount;
    // CPUID 0x80000021 EAX bit 4: Zen 5's erratum 1718 fixed in microcode (Linux's TLBSYNC_SFW_NO).
    bool tlbsyncFixed;
    bool globalPages;
    bool pcid;
    bool invpcid;
    // Intel's microcode revision.
    uint32_t microcode;
};

struct TlbBroadcast {
    // broadcastMost: 0 for none.
    uint32_t mostPages;
    // Each TLBSYNC issued twice, as Linux's X86_BUG_TLBI.
    bool syncTwice;
};

// Linux's: no INVLPGB on any Zen 2, whose CPUID some clients misreport; TLBSYNC twice on Zen 5 without the fix.
struct TlbBroadcast tlbBroadcastFor(struct TlbCpu cpu);

// What arch/pcid.h is to use.
struct TlbPcid {
    bool pcid;
    bool invpcid;
};

// Linux's setup_pcid: the CPU's, unless nopcid or noinvpcid is set; no PCID on Alder and Raptor Lake until microcode
// whose INVLPG flushes global entries with PCID on, nor without global pages, whose CR4 bit flushes every PCID. With
// Linux's lines.
struct TlbPcid tlbPcidFor(struct Log *log, struct TlbCpu cpu);

extern const struct SettingsTable tlbSettings;
