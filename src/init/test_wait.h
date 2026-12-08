// How long the boot tests wait for anything.
#pragma once

#include <stdint.h>

// Only a hang should reach it: the clock is real time and goes on while a busy host stops QEMU. Below the runner's
// limit (the Makefile's BOOT_TEST_TIMEOUT), so the test's panic is seen.
static constexpr uint64_t TEST_WAIT_NS = 30'000'000'000;
