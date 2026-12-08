#include "arch/user_access.h"

#include "arch/sections.h"
#include "lib/memory.h"

RO_AFTER_INIT bool userAccessSmap;

// Linux's barrier_nospec: no load after it runs, even speculatively, before the range check has resolved, so a
// mispredicted check cannot read kernel memory into the cache (Spectre v1). LFENCE waits so on Intel, and on AMD once
// DE_CFG's bit makes it dispatch-serializing, as for cpuReadTsc. Linux v6.12 on x86-64 masks the pointer instead (a
// kernel one becomes all ones and faults), which saves the fence but leans on the top of the address space faulting;
// measure before trading for it.
static inline void speculationBarrier(void) {
    __asm__ volatile("lfence" : : : "memory");
}

size_t copyFromUser(void *to, uint64_t from, size_t size) {
    size_t left = size;
    if (userAccessOk(from, size)) {
        speculationBarrier();
        left = copyUserGeneric(to, (const void *)from, size);
    }
    if (left != 0) {
        memset((char *)to + (size - left), 0, left);
    }
    return left;
}

// The barrier here too, where Linux v6.12's copy_to_user has none (its put_user masks the pointer): a mispredicted
// check must not store a program's bytes over kernel memory even speculatively, for later loads to read (Spectre v1.1).
size_t copyToUser(uint64_t to, const void *from, size_t size) {
    if (!userAccessOk(to, size)) {
        return size;
    }
    speculationBarrier();
    return copyUserGeneric((void *)to, from, size);
}
