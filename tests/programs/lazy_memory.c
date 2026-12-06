// A static Linux program whose memory comes on first touch (mm/address_space.h's addressSpaceFault), as on Linux: a
// 4 MiB bss the loader leaves unmapped, a 4 MiB array on the stack far below its first pages, a write(2) from a page
// never touched. Built by Clang without a libc (the Makefile's programs; tests/programs/start.S). A failed check ends
// it by exit_group with the check's number; once all passed it says so and recurses past the 8 MiB stack limit, where
// the kernel refuses to grow the stack and the program dies of SIGSEGV, its exit status 11.
#include <stddef.h>
#include <stdint.h>

static constexpr long SYS_write = 1;
static constexpr size_t MIB = 1024 * 1024;
static constexpr size_t PAGE = 4096;

static volatile unsigned char bss[4 * MIB];

static const char PASSED[] = "lazy_memory: 4 MiB of bss and of stack, each page on first touch\n";

static long writeCall(uint64_t fd, uint64_t buffer, uint64_t count) {
    long result;
    __asm__ volatile("syscall"
                     : "=a"(result)
                     : "a"(SYS_write), "D"(fd), "S"(buffer), "d"(count)
                     : "rcx", "r11", "memory");
    return result;
}

// Reads find the zero page, writes a page of their own, which a read elsewhere does not see.
static int checkBss(void) {
    const size_t places[] = {0, 2 * MIB + 123, sizeof bss - 1};
    for (size_t index = 0; index < sizeof places / sizeof places[0]; index++) {
        if (bss[places[index]] != 0) {
            return 1;
        }
    }
    for (size_t index = 0; index < sizeof places / sizeof places[0]; index++) {
        bss[places[index]] = (unsigned char)(index + 1);
    }
    for (size_t index = 0; index < sizeof places / sizeof places[0]; index++) {
        if (bss[places[index]] != index + 1 || bss[places[index] ^ PAGE] != 0) {
            return 2;
        }
    }
    return 0;
}

// The kernel's copy faults on a page user code never touched, and the fault maps it: one byte written, a NUL, as
// nothing but zeroes can lie there.
static int checkCopy(void) {
    return writeCall(1, (uint64_t)(uintptr_t)&bss[3 * MIB], 1) == 1 ? 0 : 3;
}

// The lowest byte first, 4 MiB below the stack's pages: Linux grows the stack to any fault below it, however far
// below the stack pointer. Then every page up, each read back.
[[gnu::noinline]] static int checkStack(void) {
    volatile unsigned char array[4 * MIB];
    for (size_t offset = 0; offset < sizeof array; offset += PAGE) {
        array[offset] = (unsigned char)(offset / PAGE);
    }
    for (size_t offset = 0; offset < sizeof array; offset += PAGE) {
        if (array[offset] != (unsigned char)(offset / PAGE)) {
            return 4;
        }
    }
    return 0;
}

// 64 KiB a frame, its lowest byte touched first; 256 frames are 16 MiB, twice the limit, so it never returns. Each
// frame is handed down and read after the call, so Clang cannot turn the recursion into a loop over one frame.
[[gnu::noinline]] static int deeper(unsigned depth, volatile unsigned char *above) {
    volatile unsigned char frame[64 * 1024];
    frame[0] = above[0];
    frame[sizeof frame - 1] = (unsigned char)depth;
    if (depth == 256) {
        return frame[0];
    }
    int below = deeper(depth + 1, frame);
    return below + frame[sizeof frame - 1];
}

int programCheck(uint64_t *stack, uint64_t registers, uint64_t flags) {
    (void)stack;
    (void)registers;
    (void)flags;
    int failed = checkBss();
    if (failed == 0) {
        failed = checkCopy();
    }
    if (failed == 0) {
        failed = checkStack();
    }
    if (failed != 0) {
        return failed;
    }
    writeCall(1, (uint64_t)(uintptr_t)PASSED, sizeof PASSED - 1);
    return 100 + deeper(0, bss);
}
