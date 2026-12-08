// A static Linux program resizing and moving its memory by mremap(2), built by Clang without a libc (the Makefile's
// programs; tests/programs/start.S). Each answer is checked against Linux's: the refusals, a block shrunk and grown
// back in place, moved small and large with every byte, moved onto another, its old place left empty. A failed check
// ends it by exit_group with the check's number; once all passed it says so, then reads where a block was before it
// moved: SIGSEGV.
#include "syscalls.h"

#include <stdint.h>

static constexpr uint64_t PAGE = 4096;
// Past 33 pages, so the TLB is flushed whole, and holding whole page tables (512 pages each) wherever it starts.
static constexpr uint64_t MANY = 1600;

// Linux's values (include/uapi/asm-generic/mman-common.h, linux/mman.h).
static constexpr uint64_t PROT_READ = 0x1;
static constexpr uint64_t PROT_WRITE = 0x2;
static constexpr uint64_t MAP_PRIVATE = 0x02;
static constexpr uint64_t MAP_ANONYMOUS = 0x20;
static constexpr uint64_t MREMAP_MAYMOVE = 1;
static constexpr uint64_t MREMAP_FIXED = 2;
static constexpr uint64_t MREMAP_DONTUNMAP = 4;
static constexpr long ENOMEM = 12;
static constexpr long EFAULT = 14;
static constexpr long EINVAL = 22;

static const char PASSED[] = "mremap_check: blocks grown, shrunk, moved and refused as Linux's\n";

static uint64_t map(uint64_t pages) {
    long mapped =
        linuxCall6(SYS_mmap, 0, pages * PAGE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, UINT64_MAX, 0);
    return mapped > 0 ? (uint64_t)mapped : 0;
}

static long remap(uint64_t address, uint64_t oldPages, uint64_t newPages, uint64_t flags, uint64_t to) {
    return linuxCall6(SYS_mremap, address, oldPages * PAGE, newPages * PAGE, flags, to, 0);
}

static volatile uint32_t *wordAt(uint64_t address) {
    return (volatile uint32_t *)(uintptr_t)address;
}

static int checkRefused(uint64_t block) {
    if (remap(block + 1, 1, 1, 0, 0) != -EINVAL || remap(block, 1, 1, 8, 0) != -EINVAL ||
        remap(block, 1, 0, 0, 0) != -EINVAL || remap(block, 1, 1, MREMAP_FIXED, 0) != -EINVAL) {
        return 1;
    }
    return remap(PAGE, 1, 1, 0, 0) != -EFAULT || remap(block, 0, 1, MREMAP_MAYMOVE, 0) != -EINVAL ? 2 : 0;
}

// Four pages cut to two, then back: the room is still there, the pages given up zero again.
static int checkInPlace(uint64_t block) {
    *wordAt(block) = 1;
    *wordAt(block + 3 * PAGE) = 2;
    if (remap(block, 4, 2, 0, 0) != (long)block || remap(block, 2, 4, 0, 0) != (long)block) {
        return 3;
    }
    if (*wordAt(block) != 1 || *wordAt(block + 3 * PAGE) != 0) {
        return 4;
    }
    // From the middle of its region there is no room.
    return remap(block, 1, 2, 0, 0) != -ENOMEM ? 5 : 0;
}

// pages written and read, so the TLB holds the old place; then grown by a page from a region's middle, so it must move.
static int checkMoved(uint64_t pages, int failure, uint64_t *old) {
    uint64_t block = map(pages + 1);
    if (block == 0) {
        return failure;
    }
    for (uint64_t page = 0; page < pages; page++) {
        *wordAt(block + page * PAGE) = (uint32_t)page + 1;
    }
    long result = remap(block, pages, pages + 1, MREMAP_MAYMOVE, 0);
    if (result <= 0 || (uint64_t)result == block) {
        return failure + 1;
    }
    for (uint64_t page = 0; page < pages; page++) {
        if (*wordAt((uint64_t)result + page * PAGE) != page + 1) {
            return failure + 2;
        }
    }
    *old = block;
    return *wordAt((uint64_t)result + pages * PAGE) != 0 ? failure + 3 : 0;
}

// Onto a page in the TLB: the new page must be read there. Then away again, the old region left: zeros must be read.
static int checkPlaced(uint64_t block) {
    uint64_t other = map(1);
    if (other == 0) {
        return 14;
    }
    *wordAt(other) = 7;
    *wordAt(block) = 8;
    if (remap(block, 1, 1, MREMAP_MAYMOVE | MREMAP_FIXED, other) != (long)other || *wordAt(other) != 8) {
        return 15;
    }
    long result = remap(other, 1, 1, MREMAP_MAYMOVE | MREMAP_DONTUNMAP, 0);
    if (result <= 0 || (uint64_t)result == other) {
        return 16;
    }
    return *wordAt((uint64_t)result) != 8 || *wordAt(other) != 0 ? 17 : 0;
}

int programCheck(uint64_t *stack, uint64_t registers, uint64_t flags) {
    (void)stack;
    (void)registers;
    (void)flags;
    uint64_t block = map(4);
    if (block == 0) {
        return 18;
    }
    uint64_t old = 0;
    int failed = checkRefused(block);
    if (failed == 0) {
        failed = checkInPlace(block);
    }
    if (failed == 0) {
        failed = checkMoved(MANY, 6, &old);
    }
    if (failed == 0) {
        failed = checkPlaced(block);
    }
    if (failed == 0) {
        failed = checkMoved(3, 10, &old);
    }
    if (failed != 0) {
        return failed;
    }
    linuxWrite(1, (uint64_t)(uintptr_t)PASSED, sizeof PASSED - 1);
    return (int)*wordAt(old) + 100;
}
