// The vDSO's two mappings, the same physical pages in every program (docs/architecture/vdso.md): the clock's page
// (time/clock_page.h) and the library built from src/vdso/, fitted to the CPU.
#pragma once

#include "proc/exec.h"

// Filled while the kernel starts, from where spaces says the kernel's image lies, before the direct map's view of it is
// read-only. rdpid: the library reads the core's number by RDPID, not from the GDT.
const struct ExecVdso *vdsoStart(const struct AddressSpaceMemory *spaces, bool rdpid);
