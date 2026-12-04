// Nanoseconds in the units the kernel counts time in, one place for every system (CLAUDE.md rule 10).
#pragma once

#include <stdint.h>

static constexpr uint64_t NS_PER_US = 1'000;
static constexpr uint64_t NS_PER_SECOND = 1'000'000'000;
