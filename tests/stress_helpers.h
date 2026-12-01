#pragma once

#include <stddef.h>
#include <stdint.h>

// The allocators' stress tests (docs/research/STRESS.md): random steps against a model, each block patterned.

// Steps a stress test takes: Linux's smoke scale for its vmalloc test (10,000 loops ten times).
static constexpr unsigned STRESS_STEPS = 100'000;

// stressCheck's answer when every byte holds its pattern.
static constexpr size_t STRESS_INTACT = SIZE_MAX;

// Each byte of size bytes at bytes, which sit at address, written from its address XOR key. A fresh key per block,
// so two blocks overlapping write different bytes where they meet, which the address alone would not.
void stressFill(void *bytes, size_t size, uint64_t address, uint64_t key);

// The offset of the first byte not zero, or STRESS_INTACT.
size_t stressCheckZero(const void *bytes, size_t size);

// The offset of the first byte not holding stressFill's pattern, or STRESS_INTACT.
size_t stressCheck(const void *bytes, size_t size, uint64_t address, uint64_t key);
