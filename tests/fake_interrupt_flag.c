// The fake interrupt flag's variable (tests/fake/arch/interrupt_flag.h): on in every thread, as on a running core.
#include "arch/interrupt_flag.h"

static thread_local bool interruptsOn = true;

bool *fakeInterruptsOnHere(void) {
    return &interruptsOn;
}
