// A static Linux "hello world" built by Clang without a libc (the Makefile's programs; tests/programs/start.S calls
// programCheck, then exit_group with its result). write(2)'s refusals first, each as Linux answers it, then the
// greeting on fd 1. The exit code is the number of the first check that failed, 0 when all passed.
#include "syscalls.h"

#include <stddef.h>
#include <stdint.h>

static constexpr long EBADF = 9;
static constexpr long EFAULT = 14;

// The kernel's half: a number, not a pointer stored in data, so the static-pie needs no relocation.
static constexpr uint64_t KERNEL_ADDRESS = 0xffffffff80000000;

static const char GREETING[] = "Hello, world!\n";
static constexpr size_t GREETING_LENGTH = sizeof GREETING - 1;

int programCheck(uint64_t *stack, uint64_t registers, uint64_t flags) {
    (void)stack;
    (void)registers;
    (void)flags;
    uint64_t greeting = (uint64_t)(uintptr_t)GREETING;
    if (linuxWrite(3, greeting, 1) != -EBADF) {
        return 1;
    }
    // Linux's fd is an unsigned int: all ones is a closed fd, not -1.
    if (linuxWrite(UINT64_MAX, greeting, 1) != -EBADF) {
        return 2;
    }
    // Page 0 is unmapped: the copy faults, the kernel's fixup answers.
    if (linuxWrite(1, 0, 1) != -EFAULT) {
        return 3;
    }
    if (linuxWrite(1, KERNEL_ADDRESS, 1) != -EFAULT) {
        return 4;
    }
    if (linuxWrite(1, greeting, UINT64_MAX) != -EFAULT) {
        return 5;
    }
    if (linuxWrite(1, 0, 0) != 0) {
        return 6;
    }
    if (linuxWrite(1, greeting, GREETING_LENGTH) != (long)GREETING_LENGTH) {
        return 7;
    }
    return 0;
}
