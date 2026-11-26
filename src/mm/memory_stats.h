// Memory's numbers in Linux's words (docs/research/STRESS.md): its boot line and /proc/buddyinfo's lines, the text the
// /proc files will print in phase 4, read from the allocators' counters, so a line costs nothing beyond its printing.
//
// Linux's zones are our pools: the low pool is DMA32 and the high one Normal. Linux also keeps a DMA zone below 16 MiB
// for ISA devices; we have none, so the low pool holds that memory too.
#pragma once

#include "mm/buddy.h"

#include <stddef.h>
#include <stdint.h>

// The kernel image's parts in bytes, as Linux's mem_init_print_info measures them.
struct MemoryImageSizes {
    uint64_t code;
    uint64_t rwdata;
    uint64_t rodata;
    uint64_t init;
    uint64_t bss;
};

// Linux's boot line, without its newline: `Memory: <free>K/<RAM>K available (... kernel code, ... rwdata, ... rodata,
// ... init, ... bss, ... reserved, ... cma-reserved)`. Free counts the buddy's lists, not the cores' caches, as
// Linux's nr_free_pages; reserved is RAM the buddy was never given. ramPages is every page of RAM in the memory map.
// As formatText: at most size bytes, the length the whole needs returned.
size_t memoryStatsBootLine(const struct Buddy *buddy, uint64_t ramPages, const struct MemoryImageSizes *image,
                           char *text, size_t size);

// pool's /proc/buddyinfo line, without its newline: `Node 0, zone <name in 8> ` and each order's free blocks in 6
// columns and a space. As formatText.
size_t memoryStatsBuddyInfo(const struct Buddy *buddy, enum BuddyPool pool, char *text, size_t size);
