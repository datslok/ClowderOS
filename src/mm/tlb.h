// Flushing the TLB after kernel mappings change, as Linux's flush_tlb_kernel_range (docs/research/VMALLOC.md): one
// invlpg a page up to a ceiling, the whole TLB above it. The instructions come through TlbOps, so the tests can count
// them. One core until phase 3; then the flush goes to every core (the roadmap's TLB shootdowns).
#pragma once

#include <stdint.h>

// Linux's tlb_single_page_flush_ceiling: "large enough to cover the vast majority (at least 95%) of allocations", each
// single flush about 100 ns, so a flush costs at most about 3 µs before the whole TLB is cheaper.
static constexpr uint64_t TLB_SINGLE_PAGE_FLUSH_CEILING = 33;

struct TlbOps {
    // invlpg: the one page's entries, global ones too.
    void (*flushPage)(void *context, uint64_t virtual);
    // Every entry, global ones too.
    void (*flushAll)(void *context);
    void *context;
};

// The pages of [start, start + size), start page-aligned: each by itself up to the ceiling, all above it. A huge page
// counts as its 4 KiB pages, as Linux's, so one goes to a whole flush.
void tlbFlushKernelRange(const struct TlbOps *ops, uint64_t start, uint64_t size);
