// The kernel's memory brought up at boot, in order (docs/architecture/memory.md): the early allocator, then the
// kernel's own page tables (the direct map, the kernel's image, the screen), each read back and logged.
#pragma once

#include "boot/boot.h"
#include "mm/address_space.h"
#include "mm/buddy.h"
#include "mm/page_table.h"
#include "mm/slab.h"
#include "mm/vmalloc.h"
#include "mm/vmalloc_area.h"

#include <stdint.h>

struct KernelMemory {
    // Page-table isolation this boot (init/isolation.h), decided before memoryStart: no kernel page is global.
    bool isolated;
    // Set before memoryStart for RETURN_SAFE_ZEN4; then the safe return's 2 MiB stretch (arch/safe_return.h), else 0.
    bool wantsSafeReturn;
    uint64_t safeReturn;
    // The physical address of the kernel's own top-level table.
    uint64_t pageTable;
    // The kernel's own boot stack, [bottom, top); its guard page, below the bottom, the tables leave unmapped.
    uintptr_t bootStackBottom;
    uintptr_t bootStackTop;
    // The screen's pixels in the kernel's tables, write-combining; nullptr without a screen.
    void *framebuffer;
    // What the switch turned on beside no-execute and write protection, which it requires: what the CPU has.
    bool globalPages;
    bool smep;
    bool smap;
    bool umip;
    // TLB entries kept by address space (arch/pcid.h).
    bool pcid;
    // Physical memory once the per-page array is up (memoryStartPages), kmalloc's slab on it, and the vmalloc
    // area's addresses, records from kmalloc.
    struct Buddy buddy;
    // Every page of RAM in the memory map, for the stats' MemTotal line.
    uint64_t ramPages;
    // Table pages from the buddy, once it is up; lowTables' below 4 GiB.
    struct PageTableMemory tables;
    struct PageTableMemory lowTables;
    struct Slab slab;
    struct VmallocArea vmallocArea;
    // vmalloc over the area, the tables and the buddy.
    struct Vmalloc vmalloc;
    // User memory's zeroed pages, and address spaces over them and the tables, each sharing the kernel half; their
    // tables come from spaceTables, which with page-table isolation makes pairs.
    struct PageTableMemory userPages;
    struct PageTableMemory spaceTables;
    struct AddressSpaceMemory spaces;
};

// Address spaces made and not yet freed, for the boot's tests.
unsigned memorySpacesAlive(void);

// Builds them, panicking on any failure: the kernel cannot run on without its tables.
void memoryStart(const struct BootInfo *info, struct KernelMemory *memory);

// Switches to the kernel's tables, on the kernel's own stack (the loader's may be gone with the loader's tables):
// no-execute on (a panic without it, as every entry uses the bit), Linux's PAT, the tables, write protection, then
// global pages, SMEP, SMAP and UMIP where the CPU has them. info's framebuffer and direct map then point into the
// kernel's tables. Draws and logs nothing: until the console is moved (consoleMoveScreen), the screen's old address
// is unmapped.
void memorySwitch(struct BootInfo *info, struct KernelMemory *memory);

// Once nothing more is written there: the data read-only after init (RO_AFTER_INIT, arch/sections.h) loses its write
// right, and the direct map's view of it, the code and the read-only data theirs, the TLB flushed, read back and
// logged, as Linux's mark_rodata_ro. Panics on failure. After the code is patched (init/patch.h).
void memoryProtectAfterInit(const struct BootInfo *info, struct KernelMemory *memory);

// The kernel's pages in [start, start + size) lose their write right, the TLB flushed; a panic naming what on failure.
void memoryWriteProtect(struct KernelMemory *memory, uintptr_t start, uint64_t size, const char *what);

// The CR4 bits the switch turned on (global pages, SMEP, SMAP, UMIP, PCID), which every other core turns on too.
uint64_t memoryProtections(const struct KernelMemory *memory);

// The loader's reclaimable memory to the buddy, once no core runs in it (smp/wake.h); logged. Nothing reads the
// hand-over's loader-side parts again: the core list, the kernel file.
void memoryReclaimLoader(const struct BootInfo *info, struct KernelMemory *memory);

// Logs the page caches' sizes, Linux's from the pools' pages and the cores that run (mm/buddy.h), once the loader's
// memory is reclaimed or kept, so they are final.
void memoryLogCaches(const struct KernelMemory *memory);

// Linux's boot line of memory's use and /proc/buddyinfo's lines, now: the boot's, and the serial command `memory`.
void memoryLogStats(struct KernelMemory *memory);

// Between the switch and memoryStartPages: size bytes from the early allocator, page-aligned, in the direct map, kept
// for the kernel's life (never freed); nullptr when none is left. For ACPI's lists, read before the cores are counted.
void *memoryEarlyAllocate(size_t size);

// Logs what the switch turned on, once the console draws at the screen's new address.
void memoryLogSwitch(const struct KernelMemory *memory);

// Firmware's tables (ACPI's) for reading, through the kernel's ioMap: write-back, as Linux maps them, and read-only,
// as the kernel never writes them. 0 or ioMap's error.
int memoryMapFirmware(uint64_t physical, uint64_t size, const void **address);
// Takes back a mapping memoryMapFirmware or memoryMapRegisters made.
void memoryUnmap(const void *address);

// A device's registers (the xAPIC's page, the IOAPIC's) through the kernel's ioMap: uncached, as Linux's ioremap,
// so every read and write reaches the device in order, and writable. 0 or ioMap's error.
int memoryMapRegisters(uint64_t physical, uint64_t size, void **address);

// page reserved; then makes room for each core counted (smp/cores.h): page caches, magazines, lock nodes; hands what
// the early allocator left to the buddy (mm/buddy.h), zeroing as init_on_alloc says and panicking on a bad free, and
// closes the early allocator; the loader's memory waits for memoryReclaimLoader. Reads back a record
// and a page from the buddy; logs the array's size and the free memory. Then starts kmalloc
// (mm/slab.h), panicking on a bad kfree, and checks a block of every class and a big one; then the vmalloc area
// (mm/vmalloc_area.h), handed the boot's mappings, checked with a range reserved and released; the TLB's flush
// (mm/tlb.h), checked by a page remapped; vmalloc (mm/vmalloc.h), checked with a huge page and a small one;
// and ioUnmap (mm/io_map.h), checked with a second mapping of the screen's first page.
void memoryStartPages(const struct BootInfo *info, struct KernelMemory *memory);

// Page-table isolation (init/isolation.h): every address space from now on a pair of top-level tables, the user's
// copying userRoot's kernel half. Before the first space.
void memoryIsolateSpaces(struct KernelMemory *memory, uint64_t userRoot);

// Once every core runs, with interrupts on: each other core fills its own magazines, asked by the call-function
// interrupt; then this core's slabDrain asks each to empty them, and none may be left. Panics when a core cannot be
// asked or keeps slots.
void memoryCheckCoresDrain(struct KernelMemory *memory);

// Once every core runs, with interrupts on: each core reads a page, the page is remapped and flushed, and each must
// read the new one, for a flush of one page and of everything (mm/tlb.h). Panics when a core keeps the old entry.
void memoryCheckCoresFlush(struct KernelMemory *memory);

// Once every core runs, with interrupts on: each other core frees a vmalloc buffer in its call-function interrupt's
// handler, where it only queues; a purge with interrupts off must leave them waiting when it cannot reach the cores,
// one with interrupts on gives them back. Panics otherwise.
void memoryCheckCoresFreeInInterrupts(struct KernelMemory *memory);
