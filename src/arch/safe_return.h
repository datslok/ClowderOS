// Safe RET against SRSO (Inception) on Zen 3 and 4 (docs/architecture/safe-return.md), Linux's srso_alias_untrain_ret
// and srso_alias_safe_ret: a return whose guess always runs into a trap, and the function an entry from user mode calls
// to throw out what a program trained there. The two share a slot of the branch predictor only if bits 2, 8, 14 and 20
// of their addresses are clear in one and set in the other, so their one page is mapped twice in a 2 MiB stretch of its
// own (mm/layout.h). Read by the assembler too.
#pragma once

// From the stretch's start, where the untraining is: the safe return, and the page it is in.
#define SAFE_RETURN_AT 0x104104
#define SAFE_RETURN_SECOND_PAGE 0x104000
// In the safe return, its ret.
#define SAFE_RETURN_RET 5

// IA32_PRED_CMD, a command written: IBPB drops every branch guess made so far, SBPB all but the returns'.
#define MSR_PRED_CMD 0x49
#define PRED_CMD_IBPB 0x01
#define PRED_CMD_SBPB 0x80

#ifndef __ASSEMBLER__

#include <stdint.h>

// Linux's write_ibpb: one of the commands above, then the return predictor filled (arch/branch_history.S).
[[gnu::sysv_abi]] void archDropGuesses(uint32_t command);

// The page in the kernel's image, read-only data there: the untraining first, then the safe return, then the thunk
// every return jumps to. Never called from C.
extern const char safeReturnPage[];
extern const char safeReturnSequence[];
extern const char safeReturnThunk[];

#endif
