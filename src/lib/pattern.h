// The stress tests' pattern (docs/research/STRESS.md): each byte of a block from its address XOR a key, so a block
// written over by another, or reached at the wrong address, shows which byte. Shared by the Windows stress tests and
// the kernel's own (mm/memory_stress.h).
#pragma once

#include <stddef.h>
#include <stdint.h>

// patternCheck's answer when every byte holds its pattern.
static constexpr size_t PATTERN_INTACT = SIZE_MAX;

// Each byte of size bytes at bytes, which sit at address, written from its address XOR key. A fresh key per block,
// so two blocks overlapping write different bytes where they meet, which the address alone would not.
void patternFill(void *bytes, size_t size, uint64_t address, uint64_t key);

// The offset of the first byte not zero, or PATTERN_INTACT.
size_t patternCheckZero(const void *bytes, size_t size);

// The offset of the first byte not holding patternFill's pattern, or PATTERN_INTACT.
size_t patternCheck(const void *bytes, size_t size, uint64_t address, uint64_t key);
