// The kernel's half of the address space, as Asterinas lays it out (docs/research/MEMORY.md), its regions moved each
// boot by KASLR, as Linux's (docs/research/KASLR.md); the kernel itself is linked at KERNEL_VIRTUAL_BASE (the
// Makefile's one home) and slid within the top 2 GiB by the loader.
#pragma once

#include "settings/settings.h"

#include <stdint.h>

// Physical memory below it is never handed out: Linux reserves the whole first 1 MiB ("some BIOSes corrupt low
// memory"; docs/research/BOOT.md).
static constexpr uint64_t LOWEST_USABLE_ADDRESS = 1024 * 1024;

// A kernel stack, each core's and the boot's: Linux's THREAD_SIZE on x86-64 without KASAN, 16 KiB.
static constexpr uint64_t KERNEL_STACK_SIZE = 16 * 1024;

// The most RAM the direct map holds, 64 TiB, a quarter of the kernel's half; vmalloc's size, 32 TiB, for scattered
// pages made contiguous and device memory; the most the per-page array takes, 64 bytes a 4 KiB page of 64 TiB.
static constexpr uint64_t DIRECT_MAP_SIZE = 64ull << 40;
static constexpr uint64_t VMALLOC_SIZE = 32ull << 40;
static constexpr uint64_t PAGE_ARRAY_SIZE = 1ull << 40;

// Where the regions start with nokaslr, the places they always had.
static constexpr uint64_t DIRECT_MAP_FIXED_START = 0xffff800000000000;
static constexpr uint64_t VMALLOC_FIXED_START = 0xffffc00000000000;
static constexpr uint64_t PAGE_ARRAY_FIXED_START = 0xffffe00000000000;

// The space KASLR moves them in: from the kernel half's start to the entry area's top-level slot (mm/entry_area.h), as
// Linux's; the kernel's image has the one above, the last.
static constexpr uint64_t LAYOUT_SPACE_START = 0xffff800000000000;
static constexpr uint64_t LAYOUT_SPACE_END = 0xffffff0000000000;
// Each region starts on a 1 GiB step, at least one step past the one before: Linux's PUD_SIZE.
static constexpr uint64_t LAYOUT_STEP = 1ull << 30;

// Where the regions are this boot: Linux's page_offset_base, vmalloc_base and vmemmap_base.
struct KernelLayout {
    // Physical address p at directMapStart + p, for p below directMapSize.
    uint64_t directMapStart;
    uint64_t directMapSize;
    uint64_t vmallocStart;
    // Page number n's record at pageArrayStart + n * sizeof(struct Page), the array at most pageArraySize.
    uint64_t pageArrayStart;
    uint64_t pageArraySize;
    // The room the regions moved in, beyond their sizes and gaps: 0 when fixed.
    uint64_t room;
};

static constexpr struct KernelLayout LAYOUT_FIXED = {
    .directMapStart = DIRECT_MAP_FIXED_START,
    .directMapSize = DIRECT_MAP_SIZE,
    .vmallocStart = VMALLOC_FIXED_START,
    .pageArrayStart = PAGE_ARRAY_FIXED_START,
    .pageArraySize = PAGE_ARRAY_SIZE,
    .room = 0,
};

// A whole number below bound, every one as likely: the kernel's randomBelow, a test's fake.
typedef uint32_t LayoutPick(void *context, uint32_t bound);

// Linux's kernel_randomize_memory: the direct map sized to ramTop (the top of RAM) in whole TiB, the page array to
// its records, vmalloc its own; in that order, the room they leave shared out, each moved by pick's number of steps
// from its share. Unlike Linux's, the room counts the steps between regions, so the last never passes the space.
void layoutRandomize(struct KernelLayout *layout, uint64_t ramTop, LayoutPick *pick, void *context);

// Where the safe return's 2 MiB stretch goes (arch/safe_return.h): a multiple of 2 MiB in the top 2 GiB, so every jump
// reaches it, clear of the kernel's image [imageStart, imageEnd) and of the last one, where error values point. Over
// 1,000 places, whatever the kernel's slide, so knowing one says little of the other.
uint64_t layoutSafeReturn(uint64_t imageStart, uint64_t imageEnd, LayoutPick *pick, void *context);

// The kernel's layout this boot: LAYOUT_FIXED until memory's start chooses, then read-only (RO_AFTER_INIT).
extern struct KernelLayout kernelLayout;

// Linux's nokaslr: the regions stay at their fixed places.
bool layoutKaslrOff(void);

extern const struct SettingsTable layoutSettings;

// Physical address p through the direct map, Linux's __va.
static inline void *directMapAddress(uint64_t physical) {
    return (void *)(uintptr_t)(kernelLayout.directMapStart + physical);
}
