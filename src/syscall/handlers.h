// The handlers syscall/table.c registers, one a Linux call, named as Linux's sys_<name> in our case
// (syscall/syscall.h's SyscallHandler).
#pragma once

#include "syscall/syscall.h"

[[noreturn]] int64_t sysExit(struct InterruptFrame *frame);
int64_t sysSchedYield(struct InterruptFrame *frame);
