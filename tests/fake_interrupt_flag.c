// The fake interrupt flag's variable (tests/fake/arch/interrupt_flag.h): on in every thread, as on a running core.
#include "arch/interrupt_flag.h"

thread_local bool fakeInterruptsOn = true;
