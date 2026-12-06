// A static Linux program moving its heap's end with brk(2), built by Clang without a libc (the Makefile's programs;
// tests/programs/start.S). Each answer is checked against Linux's: the break returned on success, the old one on a
// refusal; new pages read zero, pages given back and taken again are fresh; a page kept below the next mapping; more
// than RAM refused. A failed check ends it by exit_group with the check's number; once all passed it says so and reads
// the heap's first page, given back, and the kernel ends it by SIGSEGV, its exit status 11.
#include "syscalls.h"

#include <stdint.h>

static constexpr uint64_t PAGE = 4096;
static constexpr uint64_t TIB = 1ull << 40;

// Linux's values (include/uapi/asm-generic/mman-common.h, mman.h).
static constexpr uint64_t PROT_READ = 0x1;
static constexpr uint64_t PROT_WRITE = 0x2;
static constexpr uint64_t MAP_PRIVATE = 0x02;
static constexpr uint64_t MAP_ANONYMOUS = 0x20;
static constexpr uint64_t MAP_FIXED_NOREPLACE = 0x100000;

static const char PASSED[] = "brk_check: the heap grown, shrunk and refused as Linux's\n";

static uint64_t brkCall(uint64_t address) {
    return (uint64_t)linuxCall3(SYS_brk, address, 0, 0);
}

static volatile unsigned char *bytesAt(uint64_t address) {
    return (volatile unsigned char *)(uintptr_t)address;
}

// The start below which brk refuses; new memory zero and kept.
static int checkGrown(uint64_t start) {
    if (start == 0 || start % PAGE != 0) {
        return 1;
    }
    if (brkCall(start - 1) != start) {
        return 2;
    }
    if (brkCall(start + 1) != start + 1) {
        return 3;
    }
    volatile unsigned char *heap = bytesAt(start);
    if (heap[0] != 0) {
        return 4;
    }
    heap[0] = 7;
    if (brkCall(start + 3 * PAGE + 5) != start + 3 * PAGE + 5) {
        return 5;
    }
    if (heap[3 * PAGE] != 0) {
        return 6;
    }
    heap[3 * PAGE] = 9;
    return heap[0] != 7 ? 7 : 0;
}

// Shrunk and grown again: the page given back comes back zero, the one kept keeps its byte.
static int checkShrunk(uint64_t start) {
    volatile unsigned char *heap = bytesAt(start);
    if (brkCall(start + 1) != start + 1) {
        return 8;
    }
    if (brkCall(start + 3 * PAGE + 5) != start + 3 * PAGE + 5) {
        return 9;
    }
    if (heap[3 * PAGE] != 0) {
        return 10;
    }
    return heap[0] != 7 ? 11 : 0;
}

// More than RAM refused; a page kept free below a mapping placed above the heap.
static int checkRefused(uint64_t start) {
    if (brkCall(start + TIB) != start + 3 * PAGE + 5) {
        return 12;
    }
    uint64_t above = start + 8 * PAGE;
    long mapped = linuxCall6(SYS_mmap, above, PAGE, PROT_READ | PROT_WRITE,
                             MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, UINT64_MAX, 0);
    if (mapped != (long)above) {
        return 13;
    }
    if (brkCall(above - PAGE + 1) != start + 3 * PAGE + 5) {
        return 14;
    }
    return brkCall(above - PAGE) != above - PAGE ? 15 : 0;
}

int programCheck(uint64_t *stack, uint64_t registers, uint64_t flags) {
    (void)stack;
    (void)registers;
    (void)flags;
    uint64_t start = brkCall(0);
    int failed = checkGrown(start);
    if (failed == 0) {
        failed = checkShrunk(start);
    }
    if (failed == 0) {
        failed = checkRefused(start);
    }
    if (failed == 0 && brkCall(start) != start) {
        failed = 16;
    }
    if (failed != 0) {
        return failed;
    }
    linuxWrite(1, (uint64_t)(uintptr_t)PASSED, sizeof PASSED - 1);
    return 100 + bytesAt(start)[0];
}
