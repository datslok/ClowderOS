// Defences between programs (speculation/wishes.h): prctl(2)'s PR_SET_SPECULATION_CTRL by Linux's bugs.c of Dec 7, 2026
// and Documentation/userspace-api/spec_ctrl.rst, when a core's branch guesses are dropped, and what a thread switch
// does for both.
#include "speculation/wishes.h"

#include "fake_core.h"
#include "lib/errno.h"
#include "speculation/speculation.h"
#include "syscall/handlers.h"
#include "test.h"

static constexpr uint64_t BASE_SLICE = 2'100'000;
static constexpr uint64_t START_NS = 1'000'000'000;

static const struct SpeculationDefences BY_PRCTL = {
    .flaws = CPU_FLAW_SPECTRE_V2 | CPU_FLAW_STORE_BYPASS,
    .ibpb = USER_BRANCHES_PRCTL,
    .stibp = USER_BRANCHES_PRCTL,
    .storeBypass = STORE_BYPASS_PRCTL,
    .storeBypassWay = STORE_BYPASS_BY_SPEC_CTRL,
};

static struct SpeculationDefences branches(enum UserBranchesDefence ibpb, enum UserBranchesDefence stibp) {
    struct SpeculationDefences defences = BY_PRCTL;
    defences.ibpb = ibpb;
    defences.stibp = stibp;
    return defences;
}

static struct SpeculationDefences stores(enum StoreBypassDefence storeBypass) {
    struct SpeculationDefences defences = BY_PRCTL;
    defences.storeBypass = storeBypass;
    return defences;
}

static bool dropped;

static int64_t set(const struct SpeculationDefences *defences, struct SpeculationWishes *wishes, uint64_t which,
                   uint64_t control) {
    dropped = false;
    return wishesSet(defences, wishes, which, control, &dropped);
}

// include/uapi/linux/prctl.h.
TEST(speculationControlsNumbersAreLinuxs) {
    CHECK_EQUAL(PR_GET_SPECULATION_CTRL, 52);
    CHECK_EQUAL(PR_SET_SPECULATION_CTRL, 53);
    CHECK_EQUAL(PR_SPEC_STORE_BYPASS, 0ull);
    CHECK_EQUAL(PR_SPEC_INDIRECT_BRANCH, 1ull);
    CHECK_EQUAL(PR_SPEC_L1D_FLUSH, 2ull);
    CHECK_EQUAL(PR_SPEC_PRCTL, 1);
    CHECK_EQUAL(PR_SPEC_ENABLE, 2);
    CHECK_EQUAL(PR_SPEC_DISABLE, 4);
    CHECK_EQUAL(PR_SPEC_FORCE_DISABLE, 8);
    CHECK_EQUAL(PR_SPEC_DISABLE_NOEXEC, 16);
    CHECK_EQUAL(syscallHandlers[157], sysPrctl);
}

TEST(aThreadTurnsStoreBypassOffAndOnAgain) {
    struct SpeculationWishes wishes = {};
    CHECK_EQUAL(wishesGet(&BY_PRCTL, &wishes, PR_SPEC_STORE_BYPASS), 3);
    CHECK_EQUAL(set(&BY_PRCTL, &wishes, PR_SPEC_STORE_BYPASS, PR_SPEC_DISABLE), 0);
    CHECK(wishes.noStoreBypass && !wishes.guardBranches && !dropped);
    CHECK_EQUAL(wishesGet(&BY_PRCTL, &wishes, PR_SPEC_STORE_BYPASS), 5);
    CHECK_EQUAL(set(&BY_PRCTL, &wishes, PR_SPEC_STORE_BYPASS, PR_SPEC_ENABLE), 0);
    CHECK(!wishes.noStoreBypass);
    CHECK_EQUAL(set(&BY_PRCTL, &wishes, PR_SPEC_STORE_BYPASS, PR_SPEC_DISABLE_NOEXEC), 0);
    CHECK(wishes.noStoreBypass);
    CHECK_EQUAL(wishesGet(&BY_PRCTL, &wishes, PR_SPEC_STORE_BYPASS), 17);
    // A plain disable then outlives execve.
    CHECK_EQUAL(set(&BY_PRCTL, &wishes, PR_SPEC_STORE_BYPASS, PR_SPEC_DISABLE), 0);
    CHECK_EQUAL(wishesGet(&BY_PRCTL, &wishes, PR_SPEC_STORE_BYPASS), 5);
    CHECK_EQUAL(set(&BY_PRCTL, &wishes, PR_SPEC_STORE_BYPASS, 0), (int64_t)-ERANGE);
    CHECK_EQUAL(set(&BY_PRCTL, &wishes, PR_SPEC_STORE_BYPASS, PR_SPEC_DISABLE | 1ull << 32), (int64_t)-ERANGE);
}

TEST(storeBypassForcedOffStaysOff) {
    struct SpeculationWishes wishes = {};
    CHECK_EQUAL(set(&BY_PRCTL, &wishes, PR_SPEC_STORE_BYPASS, PR_SPEC_FORCE_DISABLE), 0);
    CHECK_EQUAL(wishesGet(&BY_PRCTL, &wishes, PR_SPEC_STORE_BYPASS), 9);
    CHECK_EQUAL(set(&BY_PRCTL, &wishes, PR_SPEC_STORE_BYPASS, PR_SPEC_ENABLE), (int64_t)-EPERM);
    CHECK_EQUAL(set(&BY_PRCTL, &wishes, PR_SPEC_STORE_BYPASS, PR_SPEC_DISABLE_NOEXEC), (int64_t)-EPERM);
    CHECK_EQUAL(set(&BY_PRCTL, &wishes, PR_SPEC_STORE_BYPASS, PR_SPEC_DISABLE), 0);
    CHECK(wishes.noStoreBypass);
    CHECK_EQUAL(wishesGet(&BY_PRCTL, &wishes, PR_SPEC_STORE_BYPASS), 9);
}

TEST(storeBypassAnswersByTheBootsChoice) {
    struct SpeculationWishes wishes = {};
    struct SpeculationDefences defences = stores(STORE_BYPASS_NONE);
    CHECK_EQUAL(wishesGet(&defences, &wishes, PR_SPEC_STORE_BYPASS), PR_SPEC_ENABLE);
    CHECK_EQUAL(set(&defences, &wishes, PR_SPEC_STORE_BYPASS, PR_SPEC_DISABLE), (int64_t)-ENXIO);
    defences.flaws = 0;
    CHECK_EQUAL(wishesGet(&defences, &wishes, PR_SPEC_STORE_BYPASS), PR_SPEC_NOT_AFFECTED);
    defences = stores(STORE_BYPASS_DISABLE);
    CHECK_EQUAL(wishesGet(&defences, &wishes, PR_SPEC_STORE_BYPASS), PR_SPEC_DISABLE);
    CHECK_EQUAL(set(&defences, &wishes, PR_SPEC_STORE_BYPASS, PR_SPEC_ENABLE), (int64_t)-ENXIO);
    defences = stores(STORE_BYPASS_SECCOMP);
    CHECK_EQUAL(set(&defences, &wishes, PR_SPEC_STORE_BYPASS, PR_SPEC_DISABLE), 0);
    CHECK_EQUAL(wishesGet(&defences, &wishes, PR_SPEC_STORE_BYPASS), 5);
}

TEST(aThreadGuardsItsBranchesAndDropsTheGuessesMade) {
    struct SpeculationWishes wishes = {};
    CHECK_EQUAL(wishesGet(&BY_PRCTL, &wishes, PR_SPEC_INDIRECT_BRANCH), 3);
    CHECK_EQUAL(set(&BY_PRCTL, &wishes, PR_SPEC_INDIRECT_BRANCH, PR_SPEC_DISABLE), 0);
    CHECK(dropped && wishes.guardBranches && !wishes.noStoreBypass);
    CHECK_EQUAL(wishesGet(&BY_PRCTL, &wishes, PR_SPEC_INDIRECT_BRANCH), 5);
    CHECK_EQUAL(set(&BY_PRCTL, &wishes, PR_SPEC_INDIRECT_BRANCH, PR_SPEC_ENABLE), 0);
    CHECK(!dropped && !wishes.guardBranches);
    CHECK_EQUAL(set(&BY_PRCTL, &wishes, PR_SPEC_INDIRECT_BRANCH, PR_SPEC_DISABLE_NOEXEC), (int64_t)-ERANGE);
    CHECK_EQUAL(set(&BY_PRCTL, &wishes, PR_SPEC_INDIRECT_BRANCH, PR_SPEC_FORCE_DISABLE), 0);
    CHECK(dropped && wishes.guardBranches);
    CHECK_EQUAL(wishesGet(&BY_PRCTL, &wishes, PR_SPEC_INDIRECT_BRANCH), 9);
    CHECK_EQUAL(set(&BY_PRCTL, &wishes, PR_SPEC_INDIRECT_BRANCH, PR_SPEC_ENABLE), (int64_t)-EPERM);
    CHECK(wishes.guardBranches);
}

TEST(guardedBranchesAnswerByTheBootsChoice) {
    struct SpeculationWishes wishes = {};
    struct SpeculationDefences defences = branches(USER_BRANCHES_NONE, USER_BRANCHES_NONE);
    CHECK_EQUAL(wishesGet(&defences, &wishes, PR_SPEC_INDIRECT_BRANCH), PR_SPEC_ENABLE);
    CHECK_EQUAL(set(&defences, &wishes, PR_SPEC_INDIRECT_BRANCH, PR_SPEC_ENABLE), 0);
    CHECK_EQUAL(set(&defences, &wishes, PR_SPEC_INDIRECT_BRANCH, PR_SPEC_DISABLE), (int64_t)-EPERM);
    defences.flaws = 0;
    CHECK_EQUAL(wishesGet(&defences, &wishes, PR_SPEC_INDIRECT_BRANCH), PR_SPEC_NOT_AFFECTED);
    // Both always on: nothing to ask for, and no way out.
    defences = branches(USER_BRANCHES_STRICT, USER_BRANCHES_STRICT);
    CHECK_EQUAL(wishesGet(&defences, &wishes, PR_SPEC_INDIRECT_BRANCH), PR_SPEC_DISABLE);
    CHECK_EQUAL(set(&defences, &wishes, PR_SPEC_INDIRECT_BRANCH, PR_SPEC_DISABLE), 0);
    CHECK(!dropped && !wishes.guardBranches);
    CHECK_EQUAL(set(&defences, &wishes, PR_SPEC_INDIRECT_BRANCH, PR_SPEC_ENABLE), (int64_t)-EPERM);
    // Either one by choice is enough: Zen 4's default, then spectre_v2_user=prctl,ibpb.
    defences = branches(USER_BRANCHES_PRCTL, USER_BRANCHES_STRICT_PREFERRED);
    CHECK_EQUAL(set(&defences, &wishes, PR_SPEC_INDIRECT_BRANCH, PR_SPEC_DISABLE), 0);
    CHECK(wishes.guardBranches);
    wishes = (struct SpeculationWishes){};
    defences = branches(USER_BRANCHES_STRICT, USER_BRANCHES_SECCOMP);
    CHECK_EQUAL(wishesGet(&defences, &wishes, PR_SPEC_INDIRECT_BRANCH), 3);
    CHECK_EQUAL(set(&defences, &wishes, PR_SPEC_INDIRECT_BRANCH, PR_SPEC_DISABLE), 0);
    CHECK(wishes.guardBranches);
}

// As Linux without l1d_flush=on, its default.
TEST(theL1dFlushIsRefusedAndOtherControlsUnknown) {
    struct SpeculationWishes wishes = {};
    CHECK_EQUAL(wishesGet(&BY_PRCTL, &wishes, PR_SPEC_L1D_FLUSH), PR_SPEC_FORCE_DISABLE);
    CHECK_EQUAL(set(&BY_PRCTL, &wishes, PR_SPEC_L1D_FLUSH, PR_SPEC_ENABLE), (int64_t)-EPERM);
    CHECK_EQUAL(wishesGet(&BY_PRCTL, &wishes, 3), (int64_t)-ENODEV);
    CHECK_EQUAL(set(&BY_PRCTL, &wishes, 3, PR_SPEC_DISABLE), (int64_t)-ENODEV);
    CHECK_EQUAL(wishesGet(&BY_PRCTL, &wishes, 1ull << 32), (int64_t)-ENODEV);
}

// IA32_SPEC_CTRL's bits that follow the thread; an always-on one is the core's, and other registers' are not here.
TEST(aWishTurnsOnOnlyWhatFollowsTheThread) {
    const struct SpeculationWishes both = {.guardBranches = true, .noStoreBypass = true};
    const struct SpeculationWishes guarded = {.guardBranches = true};
    const struct SpeculationWishes none = {};
    CHECK_EQUAL(wishesRegister(&BY_PRCTL, &both, 0x401), 0x401 | SPEC_CTRL_STIBP | SPEC_CTRL_SSBD);
    CHECK_EQUAL(wishesRegister(&BY_PRCTL, &guarded, 0x405), 0x401 | SPEC_CTRL_STIBP);
    CHECK_EQUAL(wishesRegister(&BY_PRCTL, &none, 0x407), 0x401ull);
    struct SpeculationDefences defences = branches(USER_BRANCHES_PRCTL, USER_BRANCHES_STRICT_PREFERRED);
    CHECK_EQUAL(wishesRegister(&defences, &none, SPEC_CTRL_STIBP), SPEC_CTRL_STIBP);
    defences = branches(USER_BRANCHES_PRCTL, USER_BRANCHES_NONE);
    CHECK_EQUAL(wishesRegister(&defences, &guarded, 0), 0ull);
    defences = stores(STORE_BYPASS_DISABLE);
    CHECK_EQUAL(wishesRegister(&defences, &none, SPEC_CTRL_SSBD), SPEC_CTRL_SSBD);
    defences = BY_PRCTL;
    defences.storeBypassWay = STORE_BYPASS_BY_LS_CFG;
    CHECK_EQUAL(wishesRegister(&defences, &both, 0), SPEC_CTRL_STIBP);
}

TEST(guessesAreDroppedOnlyBetweenProgramsOneOfWhichAsked) {
    struct CoreGuesses core = {.mode = GUESSES_DROPPED_IF_ASKED};
    CHECK(!guessesMustDrop(&core, 1, false));
    CHECK(!guessesMustDrop(&core, 2, false));
    // To one that asked, then, after its own turns, away from it.
    CHECK(guessesMustDrop(&core, 3, true));
    CHECK(!guessesMustDrop(&core, 3, true));
    CHECK(guessesMustDrop(&core, 1, false));
    CHECK(!guessesMustDrop(&core, 2, false));
}

// Where Linux leaves a gap: space 2's thread that did not ask runs between space 1 and 2's thread that did.
TEST(aThreadThatAskedIsGuardedFromAProgramBeforeItsSibling) {
    struct CoreGuesses core = {.mode = GUESSES_DROPPED_IF_ASKED};
    CHECK(!guessesMustDrop(&core, 1, false));
    CHECK(!guessesMustDrop(&core, 2, false));
    CHECK(guessesMustDrop(&core, 2, true));
    CHECK(!guessesMustDrop(&core, 2, false));
    CHECK(!guessesMustDrop(&core, 2, true));
    // And the next program from it, the sibling last to run.
    CHECK(!guessesMustDrop(&core, 2, false));
    CHECK(guessesMustDrop(&core, 1, false));
}

TEST(guessesAreDroppedAtEachProgramOrNeverWhereChosen) {
    struct CoreGuesses always = {.mode = GUESSES_DROPPED_ALWAYS};
    CHECK(guessesMustDrop(&always, 1, false));
    CHECK(!guessesMustDrop(&always, 1, false));
    CHECK(guessesMustDrop(&always, 2, false));
    struct CoreGuesses never = {.mode = GUESSES_KEPT};
    CHECK(!guessesMustDrop(&never, 1, true));
    CHECK(!guessesMustDrop(&never, 2, true));
    CHECK_EQUAL((int)guessesMode(USER_BRANCHES_NONE), (int)GUESSES_KEPT);
    CHECK_EQUAL((int)guessesMode(USER_BRANCHES_STRICT), (int)GUESSES_DROPPED_ALWAYS);
    CHECK_EQUAL((int)guessesMode(USER_BRANCHES_PRCTL), (int)GUESSES_DROPPED_IF_ASKED);
    CHECK_EQUAL((int)guessesMode(USER_BRANCHES_SECCOMP), (int)GUESSES_DROPPED_IF_ASKED);
}

static unsigned storeWrites;
static bool storesOff;

static void writeStores(bool off) {
    storeWrites++;
    storesOff = off;
}

// Linux's amd_set_core_ssb_state: the first of a core's two threads to ask turns it off, the last turns it on.
TEST(zen1sTwoThreadsShareTheStoreBypassSwitch) {
    struct SharedStoreBypass shared = {};
    storeWrites = 0;
    sharedStoreBypassSet(&shared, true, writeStores);
    CHECK(storeWrites == 1 && storesOff);
    sharedStoreBypassSet(&shared, true, writeStores);
    sharedStoreBypassSet(&shared, false, writeStores);
    CHECK(storeWrites == 1 && storesOff);
    sharedStoreBypassSet(&shared, false, writeStores);
    CHECK(storeWrites == 2 && !storesOff);
}

static struct FakeCore core;
static struct AddressSpace spaces[2];
static uint64_t spaceCores[2][1];

static void startCore(void) {
    fakeCoreStart(&core, BASE_SLICE, START_NS);
    core.queue.guesses.mode = GUESSES_DROPPED_IF_ASKED;
    for (size_t index = 0; index < 2; index++) {
        // A user and a reference of the test's own, so none is ever freed.
        spaceCores[index][0] = 0;
        spaces[index] = (struct AddressSpace){
            .id = index + 1, .users = {.refs = 1}, .references = {.refs = 1}, .cores = spaceCores[index]};
    }
}

// What each thread found when it ran: guesses dropped so far, its wishes applied.
struct Found {
    unsigned drops;
    unsigned applies;
    bool noStoreBypass;
};

static void find(void *argument) {
    *(struct Found *)argument = (struct Found){
        .drops = core.guessDrops, .applies = core.wishesApplied, .noStoreBypass = core.wishesLast.noStoreBypass};
}

static char area[64];

// A thread run alone, until it exits: of space's program, or a kernel thread.
static struct Found runOne(struct AddressSpace *space, struct SpeculationWishes wishes) {
    struct Found found = {};
    struct Thread *thread = threadMake(&core.queue, find, &found, "t");
    REQUIRE(thread != nullptr);
    if (space != nullptr) {
        threadSetSpace(thread, space);
        // Marks a thread running user code; needLoad, so the switch away saves nothing into it.
        thread->fpu = (struct FpuState){.area = (void *)area, .needLoad = true};
        thread->wishes = wishes;
    }
    runQueueAdd(&core.queue, thread);
    for (unsigned turn = 0; turn < 100 && !runQueueOnlyIdle(&core.queue); turn++) {
        threadYield();
    }
    return found;
}

// The idle thread runs between: no drop for it, but its registers, which wish nothing, are set back.
TEST(aSwitchDropsGuessesAndAppliesWishesWhereTheyDiffer) {
    startCore();
    const struct SpeculationWishes none = {};
    struct Found found = runOne(&spaces[0], none);
    CHECK(found.drops == 0 && found.applies == 0);
    found = runOne(&spaces[1], (struct SpeculationWishes){.guardBranches = true});
    CHECK(found.drops == 1 && found.applies == 1);
    CHECK_EQUAL(core.wishesApplied, 2u);
    found = runOne(nullptr, none);
    CHECK(found.drops == 1 && found.applies == 2);
    found = runOne(&spaces[1], (struct SpeculationWishes){.noStoreBypass = true});
    CHECK(found.drops == 1 && found.applies == 3 && found.noStoreBypass);
    CHECK(core.wishesApplied == 4 && !core.wishesLast.noStoreBypass);
    found = runOne(&spaces[0], none);
    CHECK(found.drops == 2 && found.applies == 4);
}

static int64_t prctl(uint64_t option, uint64_t which, uint64_t control, uint64_t fourth, uint64_t fifth) {
    struct InterruptFrame frame = {.rdi = option, .rsi = which, .rdx = control, .r10 = fourth, .r8 = fifth};
    return sysPrctl(&frame);
}

// The running thread's wish holds at once, and the core knows it: the next program's switch drops the guesses, though
// no switch has seen the wish yet.
TEST(prctlsWishHoldsAtOnce) {
    startCore();
    speculationDefences = BY_PRCTL;
    CHECK(!guessesMustDrop(&core.queue.guesses, 1, false));
    CHECK_EQUAL(prctl(PR_SET_SPECULATION_CTRL, PR_SPEC_STORE_BYPASS, PR_SPEC_DISABLE, 0, 0), 0);
    CHECK(core.guessDrops == 0 && core.wishesApplied == 1 && core.wishesLast.noStoreBypass);
    CHECK_EQUAL(prctl(PR_SET_SPECULATION_CTRL, PR_SPEC_INDIRECT_BRANCH, PR_SPEC_DISABLE, 0, 0), 0);
    CHECK(core.guessDrops == 1 && core.wishesApplied == 2 && core.wishesLast.guardBranches);
    CHECK_EQUAL(prctl(PR_GET_SPECULATION_CTRL, PR_SPEC_INDIRECT_BRANCH, 0, 0, 0), 5);
    CHECK(!guessesMustDrop(&core.queue.guesses, 1, true));
    core.queue.guesses.guarded = false;
    CHECK_EQUAL(prctl(PR_SET_SPECULATION_CTRL, PR_SPEC_INDIRECT_BRANCH, PR_SPEC_DISABLE, 0, 0), 0);
    CHECK(guessesMustDrop(&core.queue.guesses, 2, false));
    // A CPU without IBPB is never sent one.
    core.queue.guesses.mode = GUESSES_KEPT;
    unsigned drops = core.guessDrops;
    CHECK_EQUAL(prctl(PR_SET_SPECULATION_CTRL, PR_SPEC_INDIRECT_BRANCH, PR_SPEC_DISABLE, 0, 0), 0);
    CHECK_EQUAL(core.guessDrops, drops);
    speculationDefences = (struct SpeculationDefences){};
}

// kernel/sys.c: unused arguments must be 0; the option is an int.
TEST(prctlRefusesAsLinux) {
    startCore();
    speculationDefences = BY_PRCTL;
    CHECK_EQUAL(prctl(PR_GET_SPECULATION_CTRL, PR_SPEC_STORE_BYPASS, 1, 0, 0), (int64_t)-EINVAL);
    CHECK_EQUAL(prctl(PR_GET_SPECULATION_CTRL, PR_SPEC_STORE_BYPASS, 0, 1, 0), (int64_t)-EINVAL);
    CHECK_EQUAL(prctl(PR_GET_SPECULATION_CTRL, PR_SPEC_STORE_BYPASS, 0, 0, 1), (int64_t)-EINVAL);
    CHECK_EQUAL(prctl(PR_SET_SPECULATION_CTRL, PR_SPEC_STORE_BYPASS, PR_SPEC_DISABLE, 1, 0), (int64_t)-EINVAL);
    CHECK_EQUAL(prctl(PR_SET_SPECULATION_CTRL, PR_SPEC_STORE_BYPASS, PR_SPEC_DISABLE, 0, 1), (int64_t)-EINVAL);
    CHECK_EQUAL(prctl(PR_SET_SPECULATION_CTRL, 9, PR_SPEC_DISABLE, 0, 0), (int64_t)-ENODEV);
    CHECK_EQUAL(core.wishesApplied, 0u);
    CHECK_EQUAL(prctl(1ull << 32 | PR_GET_SPECULATION_CTRL, PR_SPEC_STORE_BYPASS, 0, 0, 0), 3);
    CHECK_EQUAL(prctl(9999, 0, 0, 0, 0), (int64_t)-EINVAL);
    speculationDefences = (struct SpeculationDefences){};
}
