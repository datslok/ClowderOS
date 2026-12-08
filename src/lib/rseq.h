// What rseq(2) shares between a thread and the kernel, Linux v7.4's include/uapi/linux/rseq.h: the area a thread
// registers, and the critical section it names there (docs/research/RSEQ.md).
#pragma once

#include <stdint.h>

// Linux's struct rseq, its first 32 bytes.
struct RseqArea {
    uint32_t coreStart;
    uint32_t core;
    // The running critical section's struct RseqSection, 0 for none: set by the thread, cleared by the kernel.
    uint64_t section;
    uint32_t flags;
    uint32_t node;
    uint32_t concurrencyId;
    // The time slice extension's, not offered yet (ROADMAP.md): never read or written.
    uint32_t sliceControl;
};
static_assert(sizeof(struct RseqArea) == 32);

// Linux's struct rseq_cs: size bytes of code from start; a thread that lost its core inside resumes at abort.
struct RseqSection {
    uint32_t version;
    uint32_t flags;
    uint64_t start;
    uint64_t size;
    uint64_t abort;
};
static_assert(sizeof(struct RseqSection) == 32);

// Linux's RSEQ_CPU_ID_UNINITIALIZED, -1.
static constexpr uint32_t RSEQ_CORE_UNINITIALIZED = UINT32_MAX;

static constexpr unsigned RSEQ_FLAG_UNREGISTER = 1u << 0;
static constexpr unsigned RSEQ_FLAG_SLICE_EXT_DEFAULT_ON = 1u << 1;

// The first size and alignment, still taken, with the first behaviour (Linux's ABI v1).
static constexpr uint32_t RSEQ_ORIGINAL_SIZE = 32;
// AT_RSEQ_FEATURE_SIZE, Linux's offsetof(struct rseq, end): the fields above and a byte that tells the size from the
// original 32. AT_RSEQ_ALIGN is it rounded up to a power of two.
static constexpr uint32_t RSEQ_FEATURE_SIZE = 33;
static constexpr uint32_t RSEQ_ALIGN = 64;
