// Returns on Zen 1 and 2 (docs/architecture/safe-return.md), whose guesses a program can plant: Linux's
// retbleed_untrain_ret and srso_untrain_ret with their returns. An entry from user mode calls the untraining, which
// reads the return's bytes as part of another instruction, so the CPU drops the guess planted there. The return must
// start a cache line; the kernel's slide, in 4 KiB steps, keeps that.
#pragma once

#ifndef __ASSEMBLER__

// Never called from C. Against Retbleed, one thread a core: the untraining, changing the flags alone, and the return
// all others jump to.
extern const char retbleedUntrain[];
extern const char retbleedReturn[];

// Against SRSO too, two threads a core: the untraining, which changes rax; the safe return, laid out as Zen 3 and 4's
// (arch/safe_return.h's SAFE_RETURN_RET); the thunk every return jumps to.
extern const char zen2Untrain[];
extern const char zen2SafeReturn[];
extern const char zen2ReturnThunk[];

#endif
