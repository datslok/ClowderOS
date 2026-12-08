// A static Linux program timing a system call in TSC cycles, built by Clang without a libc (the Makefile's programs;
// tests/programs/start.S): the call alone, then with pages read between the calls, whose TLB entries a switch of tables
// throws away unless the CPU keeps them by PCID (docs/architecture/pcid.md). The least of many rounds, so interrupts do
// not count. Then the clock, 4 random bytes and the core's number, by system call and by the vDSO. Its numbers mean
// something only on a real CPU.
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

typedef int64_t GetRandom(void *to, uint64_t size, unsigned flags, void *state, uint64_t stateSize);
typedef int64_t GetCore(uint32_t *core, uint32_t *node, void *unused);

static int64_t calledRandom(void *to, uint64_t size, unsigned flags, void *, uint64_t) {
    return linuxCall3(SYS_getrandom, (uintptr_t)to, size, flags);
}

static int64_t calledCore(uint32_t *core, uint32_t *node, void *) {
    return linuxCall3(SYS_getcpu, (uintptr_t)core, (uintptr_t)node, 0);
}

static constexpr unsigned RANDOM_DRAWS = 24;

// The least a draw of 4 bytes took: the mean of a batch's worth, so one refill of the vDSO's is in it.
static uint64_t leastRandomCycles(GetRandom *random, void *state) {
    uint64_t least = UINT64_MAX;
    for (unsigned round = 0; round < ROUNDS; round++) {
        uint32_t word;
        uint64_t start = cycles();
        for (unsigned draw = 0; draw < RANDOM_DRAWS; draw++) {
            random(&word, sizeof word, 0, state, 144);
        }
        uint64_t took = (cycles() - start) / RANDOM_DRAWS;
        least = took < least ? took : least;
    }
    return least;
}

static uint64_t leastCoreCycles(GetCore *getCore) {
    uint64_t least = UINT64_MAX;
    for (unsigned round = 0; round < ROUNDS; round++) {
        uint32_t core;
        uint64_t start = cycles();
        getCore(&core, nullptr, nullptr);
        uint64_t took = cycles() - start;
        least = took < least ? took : least;
    }
    return least;
}

static char line[512];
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
    uint64_t random = vdso == 0 ? 0 : vdsoFind(vdso, "__vdso_getrandom");
    uint64_t getCore = vdso == 0 ? 0 : vdsoFind(vdso, "__vdso_getcpu");
    // As the vDSO asks for its state: read and write, droppable and anonymous.
    long state = linuxCall6(SYS_mmap, 0, PAGE, 3, 0x28, (uint64_t)-1, 0);
    if (gettime == 0 || random == 0 || getCore == 0 || state < 0) {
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
    addText(" by the vDSO\ncall_cost: 4 random bytes: ");
    addNumber(leastRandomCycles(calledRandom, nullptr));
    addText(" by system call, ");
    addNumber(leastRandomCycles((GetRandom *)random, (void *)state));
    addText(" by the vDSO; the core's number: ");
    addNumber(leastCoreCycles(calledCore));
    addText(", ");
    addNumber(leastCoreCycles((GetCore *)getCore));
    addText("\n");
    return linuxWrite(1, (uintptr_t)line, length) == (long)length ? 0 : 1;
}
