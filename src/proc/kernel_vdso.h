// The vDSO's two mappings, the same physical pages in every program (docs/architecture/vdso.md): the clock's page
// (time/clock_page.h) and the library built from src/vdso/.
#pragma once

#include "proc/exec.h"

// Filled while the kernel starts, from where spaces says the kernel's image lies.
const struct ExecVdso *vdsoStart(const struct AddressSpaceMemory *spaces);
