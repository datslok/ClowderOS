#pragma once

#include "lib/pattern.h"

// The allocators' stress tests (docs/research/STRESS.md): random steps against a model, each block patterned.

// Steps a stress test takes: Linux's smoke scale for its vmalloc test (10,000 loops ten times).
static constexpr unsigned STRESS_STEPS = 100'000;
