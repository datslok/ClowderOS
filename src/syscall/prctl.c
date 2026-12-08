// prctl(2), Linux's kernel/sys.c: so far only the speculation controls; any other option is -EINVAL, as Linux answers
// one it does not know.
#include "lib/errno.h"
#include "sched/thread.h"
#include "speculation/wishes.h"
#include "syscall/handlers.h"

static int64_t setSpeculation(uint64_t which, uint64_t control) {
    struct SpeculationWishes wishes = currentThread()->wishes;
    bool dropGuesses = false;
    int64_t result = wishesSet(&speculationDefences, &wishes, which, control, &dropGuesses);
    if (result == 0) {
        threadSetWishes(wishes, dropGuesses);
    }
    return result;
}

// The option is Linux's int, its high half ignored.
int64_t sysPrctl(struct InterruptFrame *frame) {
    uint64_t which = syscallArgument(frame, 1);
    uint64_t control = syscallArgument(frame, 2);
    bool restUsed = (syscallArgument(frame, 3) | syscallArgument(frame, 4)) != 0;
    switch ((int)syscallArgument(frame, 0)) {
    case PR_GET_SPECULATION_CTRL:
        return control != 0 || restUsed ? -EINVAL : wishesGet(&speculationDefences, &currentThread()->wishes, which);
    case PR_SET_SPECULATION_CTRL:
        return restUsed ? -EINVAL : setSpeculation(which, control);
    default:
        return -EINVAL;
    }
}
