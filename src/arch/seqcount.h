// A sequence count, Linux's seqcount_t (include/linux/seqlock.h): data one writer changes, serialized by a lock it
// holds, read by other cores without that lock. The count is odd while a write is under way; a reader copies the data
// and tries again if the count was odd or moved meanwhile. Readers never write, so they bounce no cache line back to
// the writer. The data is read and written with relaxed atomics; the fences are Boehm's for seqlocks in C11's model
// ("Can seqlocks get along with programming language memory models?", 2012), compiler barriers only on x86.
//
// The writer must not be interrupted by a reader on its own core, which would spin forever: Linux's seqcount_latch
// is for that case (time/clock.h).
#pragma once

#include "arch/cpu.h"

#include <stdint.h>

struct SeqCount {
    unsigned sequence;
};

// Linux's read_seqcount_begin: waits out a write under way.
static inline unsigned seqReadBegin(const struct SeqCount *count) {
    unsigned sequence;
    while (((sequence = __atomic_load_n(&count->sequence, __ATOMIC_ACQUIRE)) & 1) != 0) {
        cpuRelax();
    }
    return sequence;
}

// Linux's read_seqcount_retry: true when a write began or ended since seqReadBegin, so the copy may be torn. The
// fence keeps the data's loads before the count's: a value from a write seen means its odd count is seen too.
static inline bool seqReadRetry(const struct SeqCount *count, unsigned sequence) {
    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    return __atomic_load_n(&count->sequence, __ATOMIC_RELAXED) != sequence;
}

// Linux's write_seqcount_begin: the odd count before any of the data's stores.
static inline void seqWriteBegin(struct SeqCount *count) {
    __atomic_store_n(&count->sequence, __atomic_load_n(&count->sequence, __ATOMIC_RELAXED) + 1, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_RELEASE);
}

// Linux's write_seqcount_end: the data's stores before the even count.
static inline void seqWriteEnd(struct SeqCount *count) {
    __atomic_store_n(&count->sequence, __atomic_load_n(&count->sequence, __ATOMIC_RELAXED) + 1, __ATOMIC_RELEASE);
}
