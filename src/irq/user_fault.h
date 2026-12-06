// A fault in user code (docs/research/USER_MODE.md): the signal Linux sends for it and the line Linux logs when
// nothing handles that signal. Until signals exist each is fatal, as an unhandled one is: the thread ends, its exit
// code the signal. Pure, so the Windows tests check both.
#pragma once

#include "arch/idt.h"

#include <stddef.h>
#include <stdint.h>

// Linux's signal numbers on x86-64 (signal(7)) for the exceptions a program can raise.
// SIGKILL for a fault the OOM killer would end.
enum : int { SIGNAL_ILL = 4, SIGNAL_TRAP = 5, SIGNAL_BUS = 7, SIGNAL_FPE = 8, SIGNAL_KILL = 9, SIGNAL_SEGV = 11 };

// The signal Linux's traps.c and fault.c send for vector: its do_error_trap's, math_error's, the page fault's; any
// other vector SIGSEGV, as Linux's die() kills the task.
int userFaultSignal(unsigned vector);

// Linux's line for the fault in buffer, cut to size: a page fault's show_signal_msg ("<name>: segfault at <cr2> ip
// <rip> sp <rsp> error <code> likely on CPU <core>"), else show_signal's ("<name> trap <exception> ip:<rip>
// sp:<rsp> error:<code>", without "trap " for a general protection fault). Linux writes the process ID after the name,
// "[<pid>]": left out until there are processes.
void userFaultLine(char *buffer, size_t size, const char *name, const struct InterruptFrame *frame, uint64_t cr2,
                   unsigned core);
