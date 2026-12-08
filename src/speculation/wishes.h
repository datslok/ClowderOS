// Defences between programs (docs/architecture/between-programs.md): what a thread asks for by prctl(2)'s
// PR_SET_SPECULATION_CTRL, as Linux's arch_prctl_spec_ctrl_set, and when a core's branch guesses are dropped so one
// program's training never steers another. Pure: sched/kernel_wishes.c writes the registers.
#pragma once

#include "arch/spinlock.h"
#include "speculation/speculation.h"

#include <stdint.h>

// Linux's numbers (include/uapi/linux/prctl.h): the options, what is controlled, and the controls and answers.
static constexpr int PR_GET_SPECULATION_CTRL = 52;
static constexpr int PR_SET_SPECULATION_CTRL = 53;
static constexpr uint64_t PR_SPEC_STORE_BYPASS = 0;
static constexpr uint64_t PR_SPEC_INDIRECT_BRANCH = 1;
static constexpr uint64_t PR_SPEC_L1D_FLUSH = 2;
static constexpr int PR_SPEC_NOT_AFFECTED = 0;
static constexpr int PR_SPEC_PRCTL = 1 << 0;
static constexpr int PR_SPEC_ENABLE = 1 << 1;
static constexpr int PR_SPEC_DISABLE = 1 << 2;
static constexpr int PR_SPEC_FORCE_DISABLE = 1 << 3;
static constexpr int PR_SPEC_DISABLE_NOEXEC = 1 << 4;

// A thread's, Linux's PFA_SPEC_*; all false until it asks. ForGood: it can no longer take the wish back. UntilExec: a
// new program starts without it.
struct SpeculationWishes {
    bool guardBranches;
    bool guardBranchesForGood;
    bool noStoreBypass;
    bool noStoreBypassForGood;
    bool noStoreBypassUntilExec;
};

// Whether the two want the same of the registers.
static inline bool wishesSame(const struct SpeculationWishes *one, const struct SpeculationWishes *other) {
    return one->guardBranches == other->guardBranches && one->noStoreBypass == other->noStoreBypass;
}

// prctl's answer: 0 with wishes changed, or a negated error code. dropGuesses becomes true where the guesses made until
// now must go too.
int64_t wishesSet(const struct SpeculationDefences *defences, struct SpeculationWishes *wishes, uint64_t which,
                  uint64_t control, bool *dropGuesses);
int64_t wishesGet(const struct SpeculationDefences *defences, const struct SpeculationWishes *wishes, uint64_t which);

// IA32_SPEC_CTRL for a thread with wishes, from the core's value now: only the bits that follow the thread change.
uint64_t wishesRegister(const struct SpeculationDefences *defences, const struct SpeculationWishes *wishes,
                        uint64_t value);

enum GuessesMode : uint8_t { GUESSES_KEPT, GUESSES_DROPPED_IF_ASKED, GUESSES_DROPPED_ALWAYS };
enum GuessesMode guessesMode(enum UserBranchesDefence ibpb);

// Whose branch guesses a core holds, Linux's last_user_mm_spec: the space whose program ran last (by its ID, never used
// twice); whether a thread that asked ran since that space came; whether another program's guesses may be left. Linux
// looks only when the space changes, so there a thread that asked, run after a sibling that did not, keeps the guesses
// of the program before both.
struct CoreGuesses {
    uint64_t space;
    enum GuessesMode mode;
    bool guarded;
    bool foreign;
    // Times dropped, for the boot's checks.
    uint64_t drops;
};

// Before a thread of space's program runs, guarded if it asked: whether the core's guesses must be dropped first.
bool guessesMustDrop(struct CoreGuesses *core, uint64_t space, bool guarded);

// AMD's Zen 1 has one store bypass switch for a core's two threads: off while either wants it, Linux's ssb_state.
struct SharedStoreBypass {
    struct SpinLock lock;
    unsigned askers;
};

// One of the two threads changed what it wants; write(off) is called, under the lock, where the switch must move.
// Interrupts off.
void sharedStoreBypassSet(struct SharedStoreBypass *shared, bool off, void (*write)(bool off));
