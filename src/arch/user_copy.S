// The copy between kernel and user memory (arch/user_access.h), Linux's copy_user_generic: one rep movsb, SMAP lifted
// around it alone. A fault partway stops it with RCX counting the bytes left, which the exception table's fixup returns.
// Assembled into the Windows tests too, which run it on their own memory with SMAP off.
#include "arch/asm.h"

    .text

// to in RDI, from in RSI, the size in RDX; the bytes not copied in RAX.
FUNCTION copyUserGeneric
    movq %rdx, %rcx
    STAC_IF_SMAP
1:  rep movsb
2:  CLAC_IF_SMAP
    movq %rcx, %rax
    RETURN
END copyUserGeneric
    EXCEPTION_TABLE 1b, 2b
