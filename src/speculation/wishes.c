#include "speculation/wishes.h"

#include "lib/errno.h"

static bool storesByChoice(const struct SpeculationDefences *defences) {
    return defences->storeBypass == STORE_BYPASS_PRCTL || defences->storeBypass == STORE_BYPASS_SECCOMP;
}

static bool byChoice(enum UserBranchesDefence defence) {
    return defence == USER_BRANCHES_PRCTL || defence == USER_BRANCHES_SECCOMP;
}

// Linux's is_spec_ib_user_controlled.
static bool branchesByChoice(const struct SpeculationDefences *defences) {
    return byChoice(defences->ibpb) || byChoice(defences->stibp);
}

static bool branchesOpen(const struct SpeculationDefences *defences) {
    return defences->ibpb == USER_BRANCHES_NONE && defences->stibp == USER_BRANCHES_NONE;
}

// Linux's ssb_prctl_set.
static int64_t setStoreBypass(const struct SpeculationDefences *defences, struct SpeculationWishes *wishes,
                              uint64_t control) {
    if (!storesByChoice(defences)) {
        return -ENXIO;
    }
    switch (control) {
    case PR_SPEC_ENABLE:
    case PR_SPEC_DISABLE_NOEXEC:
        if (wishes->noStoreBypassForGood) {
            return -EPERM;
        }
        break;
    case PR_SPEC_FORCE_DISABLE:
        wishes->noStoreBypassForGood = true;
        break;
    case PR_SPEC_DISABLE:
        break;
    default:
        return -ERANGE;
    }
    wishes->noStoreBypass = control != PR_SPEC_ENABLE;
    wishes->noStoreBypassUntilExec = control == PR_SPEC_DISABLE_NOEXEC;
    return 0;
}

// Linux's ib_prctl_set.
static int64_t setBranches(const struct SpeculationDefences *defences, struct SpeculationWishes *wishes,
                           uint64_t control, bool *dropGuesses) {
    switch (control) {
    case PR_SPEC_ENABLE:
        if (branchesOpen(defences)) {
            return 0;
        }
        if (!branchesByChoice(defences) || wishes->guardBranchesForGood) {
            return -EPERM;
        }
        wishes->guardBranches = false;
        return 0;
    case PR_SPEC_DISABLE:
    case PR_SPEC_FORCE_DISABLE:
        if (branchesOpen(defences)) {
            return -EPERM;
        }
        if (!branchesByChoice(defences)) {
            return 0;
        }
        wishes->guardBranches = true;
        wishes->guardBranchesForGood |= control == PR_SPEC_FORCE_DISABLE;
        *dropGuesses = true;
        return 0;
    default:
        return -ERANGE;
    }
}

int64_t wishesSet(const struct SpeculationDefences *defences, struct SpeculationWishes *wishes, uint64_t which,
                  uint64_t control, bool *dropGuesses) {
    switch (which) {
    case PR_SPEC_STORE_BYPASS:
        return setStoreBypass(defences, wishes, control);
    case PR_SPEC_INDIRECT_BRANCH:
        return setBranches(defences, wishes, control, dropGuesses);
    case PR_SPEC_L1D_FLUSH:
        // As Linux without l1d_flush=on, its default.
        return -EPERM;
    default:
        return -ENODEV;
    }
}

// Linux's ssb_prctl_get.
static int64_t getStoreBypass(const struct SpeculationDefences *defences, const struct SpeculationWishes *wishes) {
    if (defences->storeBypass == STORE_BYPASS_DISABLE) {
        return PR_SPEC_DISABLE;
    }
    if (!storesByChoice(defences)) {
        return (defences->flaws & CPU_FLAW_STORE_BYPASS) != 0 ? PR_SPEC_ENABLE : PR_SPEC_NOT_AFFECTED;
    }
    if (wishes->noStoreBypassForGood) {
        return PR_SPEC_PRCTL | PR_SPEC_FORCE_DISABLE;
    }
    if (wishes->noStoreBypassUntilExec) {
        return PR_SPEC_PRCTL | PR_SPEC_DISABLE_NOEXEC;
    }
    return PR_SPEC_PRCTL | (wishes->noStoreBypass ? PR_SPEC_DISABLE : PR_SPEC_ENABLE);
}

// Linux's ib_prctl_get.
static int64_t getBranches(const struct SpeculationDefences *defences, const struct SpeculationWishes *wishes) {
    if ((defences->flaws & CPU_FLAW_SPECTRE_V2) == 0) {
        return PR_SPEC_NOT_AFFECTED;
    }
    if (branchesOpen(defences)) {
        return PR_SPEC_ENABLE;
    }
    if (!branchesByChoice(defences)) {
        return PR_SPEC_DISABLE;
    }
    if (wishes->guardBranchesForGood) {
        return PR_SPEC_PRCTL | PR_SPEC_FORCE_DISABLE;
    }
    return PR_SPEC_PRCTL | (wishes->guardBranches ? PR_SPEC_DISABLE : PR_SPEC_ENABLE);
}

int64_t wishesGet(const struct SpeculationDefences *defences, const struct SpeculationWishes *wishes, uint64_t which) {
    switch (which) {
    case PR_SPEC_STORE_BYPASS:
        return getStoreBypass(defences, wishes);
    case PR_SPEC_INDIRECT_BRANCH:
        return getBranches(defences, wishes);
    case PR_SPEC_L1D_FLUSH:
        return PR_SPEC_FORCE_DISABLE;
    default:
        return -ENODEV;
    }
}

uint64_t wishesRegister(const struct SpeculationDefences *defences, const struct SpeculationWishes *wishes,
                        uint64_t value) {
    if (byChoice(defences->stibp)) {
        value = (value & ~SPEC_CTRL_STIBP) | (wishes->guardBranches ? SPEC_CTRL_STIBP : 0);
    }
    if (storesByChoice(defences) && defences->storeBypassWay == STORE_BYPASS_BY_SPEC_CTRL) {
        value = (value & ~SPEC_CTRL_SSBD) | (wishes->noStoreBypass ? SPEC_CTRL_SSBD : 0);
    }
    return value;
}

enum GuessesMode guessesMode(enum UserBranchesDefence ibpb) {
    if (ibpb == USER_BRANCHES_NONE) {
        return GUESSES_KEPT;
    }
    return byChoice(ibpb) ? GUESSES_DROPPED_IF_ASKED : GUESSES_DROPPED_ALWAYS;
}

bool guessesMustDrop(struct CoreGuesses *core, uint64_t space, bool guarded) {
    if (core->mode == GUESSES_KEPT) {
        return false;
    }
    guarded |= core->mode == GUESSES_DROPPED_ALWAYS;
    bool wasGuarded = core->guarded;
    if (space != core->space) {
        core->space = space;
        core->guarded = guarded;
        core->foreign = !guarded && !wasGuarded;
        return !core->foreign;
    }
    core->guarded |= guarded;
    bool drop = guarded && core->foreign;
    core->foreign &= !drop;
    return drop;
}

void sharedStoreBypassSet(struct SharedStoreBypass *shared, bool off, void (*write)(bool off)) {
    spinLock(&shared->lock);
    unsigned before = shared->askers;
    shared->askers = off ? before + 1 : before - 1;
    if ((before == 0) != (shared->askers == 0)) {
        write(off);
    }
    spinUnlock(&shared->lock);
}
