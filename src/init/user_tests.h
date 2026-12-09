// The boot's user-mode tests (docs/architecture/boot-tests.md): programs from init/user_programs.S run on a user page.
#pragma once

#include "boot/boot.h"
#include "mm/address_space.h"

// test-user, on 2 CPUs, programs on CPU 1. One makes system calls: a number Linux has none for and -1 are -ENOSYS,
// both logged; sched_yield is 0; every register a call keeps comes back, the return address in rcx; it exits with 0.
// A spinner that never enters the kernel is preempted by the slice's timer, so a kernel thread on its core runs and
// releases it; an NMI backtrace meanwhile finds it in user mode. NMIs are sent at a program making calls until 5 came
// at the syscall entry's first instruction, the user's GS and table still loaded, and with page-table isolation 5 after
// the exit's switch to the program's table. Where IBRS is set at entry it is on in the kernel however it was entered;
// with test-ibrs on QEMU, on a register programs can read, also off in user mode. Six faulting programs (ud2, cli, a
// kernel read, int3, int1, 0 / 0) each end by Linux's signal for their exception, its line logged. A panic on anything
// else.
void userTestPrograms(const struct AddressSpaceMemory *memory);

// test-wishes, after test-user: two programs on CPU 1 take turns, then two threads of one. A thread that asked for
// guarded branches and no store bypass by prctl reads its bits in the stand-in register at every turn, one that did
// not never does. CPU 1's branch guesses are dropped between the programs only once one asked, never between threads
// of one program but for their own prctl. A panic on anything else.
void userTestWishes(const struct AddressSpaceMemory *memory);

// test-entry-debug, on 2 CPUs: a hardware breakpoint on the syscall entry's first instruction, hit by a program's call,
// so a #DB comes in the kernel with the user's GS, stack and, with page-table isolation, table loaded. It must be
// reported and panic as any kernel fault; returning is the test's failure, a panic of its own.
void userTestEntryDebug(const struct AddressSpaceMemory *memory);

// test-elf, on 2 CPUs, with Limine's modules stack_check and stack_check_pie (tests/programs/stack_check.c): each
// loaded by proc/exec.h with three arguments and two environment strings, run on CPU 1, checking its registers, stack
// and memory, and exiting with 0; the static-pie loaded twice, at different random places below its stack. A panic
// on anything else. Then the other programs of tests/programs/, each by its module's name, but those whose bits are
// set in skipped, each logged as skipped.
void userTestElf(const struct BootInfo *info, uint64_t skipped);

// test-elf-skip=, a handler (settings/settings.h): the comma-separated programs test-elf leaves out, so it runs on a
// real machine (clock_check wants the boot test's fixed date). Words add up; an unknown name refuses the whole word.
int userTestElfSkip(void *variable, const char *value, size_t length);
