// A static Linux program timing a system call in TSC cycles, built by Clang without a libc (the Makefile's programs;
// tests/programs/start.S): the call alone, then with pages read between the calls, whose TLB entries a switch of tables
// throws away unless the CPU keeps them by PCID (docs/architecture/pcid.md). The least of many rounds, so interrupts do
// not count. Then the clock read by system call and by the vDSO. Its numbers mean something only on a real CPU.
#include "syscalls.h"
#include "vdso.h"

#include <stddef.h>
#include <stdint.h>

static constexpr uint64_t PAGE = 4096;
// As many as a first-level data TLB holds, about.
static constexpr uint64_t PAGES = 48;
static constexpr unsigned ROUNDS = 500;

static volatile unsigned char pages[PAGES * PAGE];

static uint64_t cycles(void) {
    uint32_t low;
    uint32_t high;
    __asm__ volatile("lfence; rdtsc; lfence" : "=a"(low), "=d"(high));
    return (uint64_t)high << 32 | low;
}

static void readPages(uint64_t count) {
    for (uint64_t page = 0; page < count; page++) {
        (void)pages[page * PAGE];
    }
}

// The least a call and the reads of count pages after it took.
static uint64_t leastCycles(uint64_t count) {
    uint64_t least = UINT64_MAX;
    for (unsigned round = 0; round < ROUNDS; round++) {
        uint64_t start = cycles();
        linuxCall3(SYS_getppid, 0, 0, 0);
        readPages(count);
        uint64_t took = cycles() - start;
        least = took < least ? took : least;
    }
    return least;
}

typedef int ClockGettime(int32_t clock, int64_t time[2]);

static int calledGettime(int32_t clock, int64_t time[2]) {
    return (int)linuxCall3(SYS_clock_gettime, (uint32_t)clock, (uintptr_t)time, 0);
}

// The least a read of CLOCK_MONOTONIC took.
static uint64_t leastClockCycles(ClockGettime *gettime) {
    uint64_t least = UINT64_MAX;
    int64_t time[2];
    for (unsigned round = 0; round < ROUNDS; round++) {
        uint64_t start = cycles();
        gettime(1, time);
        uint64_t took = cycles() - start;
        least = took < least ? took : least;
    }
    return least;
}

static char line[256];
static size_t length;

static void addText(const char *text) {
    while (*text != '\0') {
        line[length++] = *text++;
    }
}

static void addNumber(uint64_t number) {
    char digits[20];
    size_t count = 0;
    do {
        digits[count++] = (char)('0' + number % 10);
        number /= 10;
    } while (number != 0);
    while (count > 0) {
        line[length++] = digits[--count];
    }
}

int programCheck(uint64_t *stack, uint64_t, uint64_t) {
    uint64_t vdso = vdsoAddress(stack);
    uint64_t gettime = vdso == 0 ? 0 : vdsoFind(vdso, "__vdso_clock_gettime");
    if (gettime == 0) {
        return 2;
    }
    for (uint64_t page = 0; page < PAGES; page++) {
        pages[page * PAGE] = 1;
    }
    addText("call_cost: ");
    addNumber(leastCycles(0));
    addText(" cycles a system call, ");
    addNumber(leastCycles(PAGES));
    addText(" with 48 pages read after it; ");
    addNumber(leastClockCycles(calledGettime));
    addText(" the clock by system call, ");
    addNumber(leastClockCycles((ClockGettime *)gettime));
    addText(" by the vDSO\n");
    return linuxWrite(1, (uintptr_t)line, length) == (long)length ? 0 : 1;
}
