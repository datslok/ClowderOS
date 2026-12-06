// The boot's user-mode tests (docs/architecture/boot-tests.md): programs from init/user_programs.S run on a user page.
#pragma once

#include "mm/address_space.h"

// test-user, on 2 CPUs: a program on CPU 1 makes system calls with interrupts off in user mode: a number Linux has
// none for and -1 are -ENOSYS, both logged; sched_yield is 0; every register a call keeps comes back, the return
// address in rcx; it exits with 0. A panic on anything else.
void userTestSyscalls(const struct AddressSpaceMemory *memory);
