// The tests' per-core data: Windows keeps its own thread data in GS, so the tests have one core whose copy is the
// variable itself.
#pragma once

#define PER_CORE
#define THIS_CORE(name) (name)
#define THIS_CORE_POINTER(name) (&(name))

static inline unsigned thisCoreNumber(void) {
    return 0;
}
