// The kernel's own image in its page tables, each kind of section with its own protection, never writable and
// executable at once (docs/research/MEMORY.md): code read and execute, read-only data read, data and .bss read and
// write. As Linux's mark_rodata_ro, not as Asterinas, which still maps its code read-write-execute.
#pragma once

#include "mm/page_table.h"

#include <stdint.h>

// Virtual addresses from the linker script (src/arch/kernel.ld), each section [start, end), page-aligned and in this
// order; physicalBase is where virtualBase lies, as the loader placed it.
struct KernelImage {
    uint64_t virtualBase;
    uint64_t physicalBase;
    uint64_t textStart;
    uint64_t textEnd;
    uint64_t rodataStart;
    uint64_t rodataEnd;
    uint64_t dataStart;
    // [dataStart, roAfterInitEnd): data written only while the kernel starts, then read-only (Linux's
    // __ro_after_init); mapped apart from the rest, so its rights can change without splitting a huge page.
    uint64_t roAfterInitEnd;
    uint64_t dataEnd;
    // A page of data left unmapped, below the boot stack, so an overflow faults instead of writing over data; 0 for
    // none.
    uint64_t guardPage;
};

// Maps the image into the tables at root, in pages up to 2 MiB, global. 0; -EINVAL for sections not page-aligned,
// out of order, below virtualBase, or a guard page not on a page of the data past the read-only-after-init part;
// pageTableMap's errors.
int kernelImageMap(const struct PageTableMemory *memory, uint64_t root, const struct KernelImage *image);
