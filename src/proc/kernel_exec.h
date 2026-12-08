// The kernel's side of loading programs (proc/exec.h): user memory, random words from the running core's generator,
// buffers from kmalloc or vmalloc, the CPU's capabilities, and Linux's norandmaps.
#pragma once

#include "proc/exec.h"
#include "settings/settings.h"

// norandmaps, as Linux's: no address of a program is randomized (randomize_va_space 0). vdso=0, as Linux's: programs
// get no vDSO.
extern const struct SettingsTable execSettings;

// The context every load uses, on spaces' memory; set once, before the first load. rdpid: vdsoStart's.
void execStart(const struct AddressSpaceMemory *spaces, bool rdpid);
const struct ExecContext *execKernelContext(void);
