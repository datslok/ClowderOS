// The kernel's entries and exits again, with page-table isolation's table switches (docs/architecture/pti.md): each
// global name ends in Isolated (arch/asm.h's ENTRY_NAME). The boot points the interrupt table and the syscall MSR here
// where it isolates, for good. Linux has one set, patched at boot; two need no code that writes code.
#define ENTRY_ISOLATED 1
#include "arch/syscall_entry.S"
#include "arch/interrupt_stubs.S"
