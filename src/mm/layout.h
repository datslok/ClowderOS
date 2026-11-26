// The kernel's half of the address space, as Asterinas lays it out (docs/research/MEMORY.md); the kernel itself sits
// at KERNEL_VIRTUAL_BASE, the top 2 GiB (the Makefile's one home).
#pragma once

#include <stdint.h>

// All of RAM, physical address p at DIRECT_MAP_START + p: 64 TiB, a quarter of the kernel's half.
static constexpr uint64_t DIRECT_MAP_START = 0xffff800000000000;
static constexpr uint64_t DIRECT_MAP_SIZE = 64ull << 40;
// Virtually contiguous memory made of scattered pages, and device memory: 32 TiB.
static constexpr uint64_t VMALLOC_START = 0xffffc00000000000;
static constexpr uint64_t VMALLOC_SIZE = 32ull << 40;
// The per-page array, 64 bytes for each 4 KiB page of the direct map: 1 TiB.
static constexpr uint64_t PAGE_ARRAY_START = 0xffffe00000000000;
static constexpr uint64_t PAGE_ARRAY_SIZE = 1ull << 40;
