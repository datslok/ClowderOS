// The linker script's names for where the kernel's sections start and end (src/arch/kernel.ld): code, read-only
// data, then data and .bss. The code's and .bss's ends are where their last bytes end; the others are page-aligned.
#pragma once

extern const char kernelCodeStart[];
extern const char kernelCodeEnd[];
extern const char kernelRodataStart[];
extern const char kernelRodataEnd[];
extern const char kernelDataStart[];
extern const char kernelDataEnd[];
extern const char kernelBssStart[];
extern const char kernelBssEnd[];
