// arch_prctl(2), Linux v6.12's do_arch_prctl_64: where the calling thread's FS and GS point.
#pragma once

#include "arch/segments.h"

#include <stdint.h>

// Linux's options (arch/x86/include/uapi/asm/prctl.h).
static constexpr int ARCH_SET_GS = 0x1001;
static constexpr int ARCH_SET_FS = 0x1002;
static constexpr int ARCH_GET_FS = 0x1003;
static constexpr int ARCH_GET_GS = 0x1004;

// The running thread's bases: the CPU's (arch/segments.h), or a test's.
struct UserBaseAccess {
    uint64_t (*read)(enum UserBase base);
    void (*write)(enum UserBase base, uint64_t value);
};

// A set past user space is -EPERM; a get's answer goes to the user address argument, -EFAULT where it cannot; any other
// option is -EINVAL.
int64_t archPrctl(const struct UserBaseAccess *access, int option, uint64_t argument);
