// The linker script's names for where the kernel's sections start and end (src/arch/kernel.ld): code, read-only
// data, then data and .bss. The code's and .bss's ends are where their last bytes end; the others are page-aligned.
#pragma once

#include "arch/patch.h"
#include "lib/extable.h"

#include <stdint.h>

// Linux's __ro_after_init: written while the kernel starts, read-only from then on (memoryProtectAfterInit,
// init/memory.h), so a stray or hostile write cannot change it. Linux's section name; its double dot keeps it from
// ever matching a variable's own section under -ffunction-sections and -fdata-sections.
#define RO_AFTER_INIT [[gnu::section(".data..ro_after_init")]]

extern const char kernelCodeStart[];
extern const char kernelCodeEnd[];
// The entries' code within it, page-aligned.
extern const char entryTextStart[];
extern const char entryTextEnd[];
// VERW's operand, in the entries' code (arch/syscall_entry.S).
extern const uint16_t verwSelector;
extern const char kernelRodataStart[];
extern const char kernelRodataEnd[];
extern const char kernelDataStart[];
// The end of the data read-only after init, which starts the data.
extern const char kernelRoAfterInitEnd[];
extern const char kernelDataEnd[];
extern const char kernelBssStart[];
extern const char kernelBssEnd[];
// The exception table's entries (lib/extable.h), in the data read-only after init: the boot sorts them first.
extern struct ExceptionTableEntry exceptionTableStart[];
extern struct ExceptionTableEntry exceptionTableEnd[];
// The places in the code the boot may patch (arch/patch.h).
extern const struct PatchSite patchSitesStart[];
extern const struct PatchSite patchSitesEnd[];
// The calls and jumps to the retpoline thunk, and the jumps those ITS would reach go by (arch/retpoline.h).
extern const int32_t retpolinePlacesStart[];
extern const int32_t retpolinePlacesEnd[];
extern const char itsJumpsStart[];
extern const char itsJumpsEnd[];
// The jumps to the return thunk (arch/returns.h).
extern const int32_t returnPlacesStart[];
extern const int32_t returnPlacesEnd[];
