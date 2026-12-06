// The boot's user-mode tests (docs/architecture/boot-tests.md): programs from init/user_programs.S run on a user page.
#pragma once

#include "boot/boot.h"
#include "mm/address_space.h"

// test-user, on 2 CPUs, programs on CPU 1. One makes system calls: a number Linux has none for and -1 are -ENOSYS,
// both logged; sched_yield is 0; every register a call keeps comes back, the return address in rcx; it exits with 0.
// A spinner that never enters the kernel is preempted by the slice's timer, so a kernel thread on its core runs and
// releases it; an NMI backtrace meanwhile finds it in user mode. Six faulting programs (ud2, cli, a kernel read,
// int3, int1, 0 / 0) each end by Linux's signal for their exception, its line logged. A panic on anything else.
void userTestPrograms(const struct AddressSpaceMemory *memory);

// test-elf, on 2 CPUs, with Limine's modules stack_check and stack_check_pie (tests/programs/stack_check.c): each
// loaded by proc/exec.h with three arguments and two environment strings, run on CPU 1, checking its registers, stack
// and memory, and exiting with 0; the static-pie loaded twice, at different random places below its stack. A panic
// on anything else.
void userTestElf(const struct BootInfo *info);
