// The kernel's half of the address space, as Asterinas lays it out (docs/research/MEMORY.md); the kernel itself is
// linked at KERNEL_VIRTUAL_BASE (the Makefile's one home) and slid within the top 2 GiB by the loader.
#pragma once

#include <stdint.h>

// Physical memory below it is never handed out: Linux reserves the whole first 1 MiB ("some BIOSes corrupt low
// memory"; docs/research/BOOT.md).
static constexpr uint64_t LOWEST_USABLE_ADDRESS = 1024 * 1024;

// A kernel stack, each core's and the boot's: Linux's THREAD_SIZE on x86-64 without KASAN, 16 KiB.
static constexpr uint64_t KERNEL_STACK_SIZE = 16 * 1024;

// All of RAM, physical address p at DIRECT_MAP_START + p: 64 TiB, a quarter of the kernel's half.
static constexpr uint64_t DIRECT_MAP_START = 0xffff800000000000;
static constexpr uint64_t DIRECT_MAP_SIZE = 64ull << 40;
// Virtually contiguous memory made of scattered pages, and device memory: 32 TiB.
static constexpr uint64_t VMALLOC_START = 0xffffc00000000000;
static constexpr uint64_t VMALLOC_SIZE = 32ull << 40;
// The per-page array, 64 bytes for each 4 KiB page of the direct map: 1 TiB.
static constexpr uint64_t PAGE_ARRAY_START = 0xffffe00000000000;
static constexpr uint64_t PAGE_ARRAY_SIZE = 1ull << 40;
