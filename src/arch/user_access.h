// Copies from and to user memory, Linux's (include/linux/uaccess.h, arch/x86/include/asm/uaccess_64.h at v6.12): the
// range checked against user space's end, then copied with SMAP lifted for the copy alone; a fault in it ends the copy
// early through the exception table (lib/extable.h, irq/exceptions.h) instead of an oops. User addresses are untrusted
// input: a kernel pointer, an unmapped page or a range past user space's end each copy nothing past where they fail.
#pragma once

#include "arch/paging.h"

#include <stddef.h>
#include <stdint.h>

// Linux's USER_PTR_MAX with 4-level paging: TASK_SIZE_MAX - 1 (arch/x86/kernel/cpu/common.c).
static constexpr uint64_t USER_POINTER_MAX = USER_SPACE_END - 1;

// SMAP is on: a user page touched outside a copy faults. Set with the CR4 bit.
extern bool userAccessSmap;

// Linux's __access_ok: the range's end, one past its last byte, at most USER_POINTER_MAX and not wrapped past 2^64.
// Linux checks only the start for a small constant size, trusting the guard page past user space to fault; every size
// takes the full check here, one compare more.
static inline bool userAccessOk(uint64_t address, uint64_t size) {
    uint64_t end = address + size;
    return end <= USER_POINTER_MAX && end >= address;
}

// The copy itself, no range check: the bytes not copied. sysv_abi, so the Windows tests run the same assembly.
[[gnu::sysv_abi]] size_t copyUserGeneric(void *to, const void *from, size_t size);

// Linux's copy_from_user: the bytes not copied, 0 when all were; those left are zeroed in to, so a short copy leaves
// no stale kernel bytes for a caller to pass on.
size_t copyFromUser(void *to, uint64_t from, size_t size);

// Linux's copy_to_user: the bytes not copied, 0 when all were.
size_t copyToUser(uint64_t to, const void *from, size_t size);
