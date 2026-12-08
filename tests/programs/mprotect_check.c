// A static Linux program changing what it may do with its memory by mprotect(2), built by Clang without a libc (the
// Makefile's programs; tests/programs/start.S). Each answer is checked against Linux's: the refusals, a page read-only
// and out of reach for the kernel's copies too, its bytes kept, code written then run, a reservation opened piece by
// piece. A failed check ends it by exit_group with the check's number; once all passed it says so and writes to a page
// it made read-only, and the kernel ends it by SIGSEGV, its exit status 11.
#include "syscalls.h"

#include <stdint.h>

static constexpr uint64_t PAGE = 4096;
static constexpr uint64_t TIB = 1ull << 40;

// Linux's values (include/uapi/asm-generic/mman-common.h, mman.h, arch/x86/include/uapi/asm/prctl.h).
static constexpr uint64_t PROT_NONE = 0x0;
static constexpr uint64_t PROT_READ = 0x1;
static constexpr uint64_t PROT_WRITE = 0x2;
static constexpr uint64_t PROT_EXEC = 0x4;
static constexpr uint64_t PROT_GROWSDOWN = 0x01000000;
static constexpr uint64_t MAP_PRIVATE = 0x02;
static constexpr uint64_t MAP_ANONYMOUS = 0x20;
static constexpr uint64_t ARCH_GET_FS = 0x1003;
static constexpr long ENOMEM = 12;
static constexpr long EFAULT = 14;
static constexpr long EINVAL = 22;

static constexpr uint64_t READ_WRITE = PROT_READ | PROT_WRITE;

static const char PASSED[] = "mprotect_check: rights changed, refused and given back as Linux's\n";

// mov $42, %eax; ret
static const unsigned char CODE[] = {0xb8, 42, 0, 0, 0, 0xc3};

static long map(uint64_t length, uint64_t prot) {
    return linuxCall6(SYS_mmap, 0, length, prot, MAP_PRIVATE | MAP_ANONYMOUS, UINT64_MAX, 0);
}

static long protect(uint64_t address, uint64_t length, uint64_t prot) {
    return linuxCall3(SYS_mprotect, address, length, prot);
}

static volatile unsigned char *bytesAt(uint64_t address) {
    return (volatile unsigned char *)(uintptr_t)address;
}

// The kernel writing 8 bytes at address, and reading one there.
static long kernelWrites(uint64_t address) {
    return linuxCall3(SYS_arch_prctl, ARCH_GET_FS, address, 0);
}

static long kernelReads(uint64_t address) {
    return linuxWrite(1, address, 1);
}

static int checkRefused(uint64_t start) {
    if (protect(start + 1, PAGE, PROT_READ) != -EINVAL || protect(start, PAGE, 0x10) != -EINVAL) {
        return 1;
    }
    if (protect(start, PAGE, PROT_READ | PROT_GROWSDOWN) != -EINVAL || protect(start, 0, PROT_READ) != 0) {
        return 2;
    }
    return protect(PAGE, PAGE, PROT_READ) != -ENOMEM ? 3 : 0;
}

// The middle page of three read-only, then out of reach, then writable again, its byte kept throughout. Each change
// follows an access, so the TLB holds the page as it was.
static int checkRights(uint64_t start) {
    uint64_t middle = start + PAGE;
    bytesAt(start)[0] = 1;
    bytesAt(middle)[9] = 2;
    bytesAt(middle)[10] = '.';
    if (protect(middle, PAGE, PROT_READ) != 0 || bytesAt(middle)[9] != 2) {
        return 4;
    }
    if (kernelWrites(middle) != -EFAULT) {
        return 5;
    }
    if (protect(middle, PAGE, PROT_NONE) != 0 || kernelReads(middle + 10) != -EFAULT) {
        return 6;
    }
    if (protect(start, 3 * PAGE, READ_WRITE) != 0 || bytesAt(middle)[9] != 2 || bytesAt(start)[0] != 1) {
        return 7;
    }
    bytesAt(middle)[9] = 3;
    return kernelWrites(middle) != 0 || bytesAt(middle)[9] != 3 ? 8 : 0;
}

// Read first, so the zero page is there; made read-only and writable again, a write gets a page of its own.
static int checkZeroPage(uint64_t first, uint64_t second) {
    if (bytesAt(first)[0] != 0 || bytesAt(second)[0] != 0) {
        return 9;
    }
    if (protect(first, PAGE, PROT_READ) != 0 || protect(first, PAGE, READ_WRITE) != 0) {
        return 10;
    }
    bytesAt(first)[0] = 5;
    return bytesAt(first)[0] != 5 || bytesAt(second)[0] != 0 ? 11 : 0;
}

static int checkCode(uint64_t page) {
    for (uint64_t place = 0; place < sizeof CODE; place++) {
        bytesAt(page)[place] = CODE[place];
    }
    if (protect(page, PAGE, PROT_READ | PROT_EXEC) != 0) {
        return 12;
    }
    int (*code)(void) = (int (*)(void))(uintptr_t)page;
    return code() != 42 ? 13 : 0;
}

// As allocators and Wine do: much reserved with no rights, pieces opened as needed. All of it is more than RAM.
static int checkReserved(void) {
    long reserved = map(TIB, PROT_NONE);
    if (reserved <= 0 || protect((uint64_t)reserved, TIB, READ_WRITE) != -ENOMEM) {
        return 14;
    }
    uint64_t piece = (uint64_t)reserved + TIB / 2;
    if (protect(piece, PAGE, READ_WRITE) != 0) {
        return 15;
    }
    bytesAt(piece)[0] = 6;
    return bytesAt(piece)[0] != 6 || kernelReads(piece + PAGE) != -EFAULT ? 16 : 0;
}

int programCheck(uint64_t *stack, uint64_t registers, uint64_t flags) {
    (void)stack;
    (void)registers;
    (void)flags;
    long mapped = map(6 * PAGE, READ_WRITE);
    if (mapped <= 0) {
        return 17;
    }
    uint64_t start = (uint64_t)mapped;
    int failed = checkRefused(start);
    if (failed == 0) {
        failed = checkRights(start);
    }
    if (failed == 0) {
        failed = checkZeroPage(start + 3 * PAGE, start + 4 * PAGE);
    }
    if (failed == 0) {
        failed = checkCode(start + 5 * PAGE);
    }
    if (failed == 0) {
        failed = checkReserved();
    }
    if (failed == 0 && protect(start, PAGE, PROT_READ) != 0) {
        failed = 18;
    }
    if (failed != 0) {
        return failed;
    }
    linuxWrite(1, (uint64_t)(uintptr_t)PASSED, sizeof PASSED - 1);
    bytesAt(start)[0] = 7;
    return 100;
}
