// A static Linux program using the vDSO, built by Clang without a libc (the Makefile's programs;
// tests/programs/start.S): found as a libc finds it, each clock between two system calls' answers, whether a system
// call was made; the core's number and random bytes; then its pages as Linux's special mappings. A failed check ends it
// by exit_group with the check's
// number; once all passed it says so and writes to the clock's page, and the kernel ends it by SIGSEGV. Run twice by
// the boot test: the second finds the library clean, though the first wrote to its copy.
#include "syscalls.h"
#include "vdso.h"

#include <stddef.h>
#include <stdint.h>

static constexpr uint64_t PAGE = 4096;
static constexpr int64_t SECOND = 1'000'000'000;
static constexpr long EACCES = 13;
static constexpr long EFAULT = 14;
static constexpr long EINVAL = 22;

// Linux's values (include/uapi/linux/mman.h and asm-generic's).
static constexpr uint64_t PROT_READ = 1;
static constexpr uint64_t PROT_WRITE = 2;
static constexpr uint64_t PROT_EXEC = 4;
static constexpr uint64_t MAP_PRIVATE_ANONYMOUS = 0x22;
static constexpr uint64_t MAP_DROPPABLE_ANONYMOUS = 0x28;
static constexpr uint64_t MADV_DONTNEED = 4;
static constexpr uint64_t MREMAP_MOVE_FIXED = 3;

static constexpr uint64_t THREAD_CPU = 3;
static constexpr uint64_t REMOVED_CLOCK = 10;
// The first of the ELF header's spare bytes, 0 in the kernel's image.
static constexpr size_t SPARE_BYTE = 15;

struct Time {
    int64_t seconds;
    int64_t parts;
};

// Where the state keeps what a program should not look at (src/vdso/random.c).
static constexpr size_t STATE_SIZE = 144;
static constexpr size_t STATE_BATCH = 96;

struct RandomState {
    unsigned char batch[STATE_BATCH];
    unsigned char key[32];
    uint64_t generation;
    unsigned char used;
    unsigned char inUse;
};

static const char BY_RDPID[] = "vdso_check: the core's number by RDPID\n";
static const char BY_GDT[] = "vdso_check: the core's number from the GDT\n";
static const char BY_TSC[] = "vdso_check: the vDSO as Linux's, the time read without a system call\n";
static const char BY_CALL[] = "vdso_check: the vDSO as Linux's, the time by its system call\n";

// The library's first byte, its pages' size, and its functions as offsets, as it moves.
static uint64_t vdso;
static uint64_t vdsoSize;
static uint64_t gettime;
static uint64_t getres;
static uint64_t getTimeOfDay;
static uint64_t getSeconds;
static uint64_t getCore;
static uint64_t getRandom;

// Where the last call's syscall instruction left RCX: inside the library when it made one, as syscall puts the return
// address there.
static uint64_t lastRcx;

// And R11, a mark before the call. getrandom uses RCX again after its system call, but R11 for nothing else, and
// syscall puts the flags there; the clock's functions do use it.
static constexpr uint64_t R11_MARK = 0x5a5a5a5a5a5a5a5a;
static uint64_t lastR11;

// A call on a 16-aligned stack below the red zone, every register a C function may change named.
static int64_t callVdso5(uint64_t offset, uint64_t first, uint64_t second, uint64_t third, uint64_t fourth,
                         uint64_t fifth) {
    uint64_t function = vdso + offset;
    register uint64_t r8 __asm__("r8") = fifth;
    register uint64_t r11 __asm__("r11") = R11_MARK;
    __asm__ volatile("mov %%rsp, %%rbx; sub $128, %%rsp; and $-16, %%rsp; call *%%rax; mov %%rbx, %%rsp"
                     : "+a"(function), "+D"(first), "+S"(second), "+d"(third), "+c"(fourth), "+r"(r8), "+r"(r11)
                     :
                     : "rbx", "r9", "r10", "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7", "xmm8",
                       "xmm9", "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15", "memory", "cc");
    lastR11 = r11;
    lastRcx = fourth;
    return (int64_t)function;
}

static int64_t callVdso(uint64_t offset, uint64_t first, const void *second) {
    return callVdso5(offset, first, (uintptr_t)second, 0, 0, 0);
}

static bool madeSystemCall(void) {
    return lastRcx >= vdso && lastRcx < vdso + vdsoSize;
}

static bool drawMadeSystemCall(void) {
    return lastR11 != R11_MARK;
}

static uint64_t address(const void *data) {
    return (uint64_t)(uintptr_t)data;
}

static int64_t nanoseconds(struct Time time) {
    return time.parts < 0 || time.parts >= SECOND ? -1 : time.seconds * SECOND + time.parts;
}

static int64_t calledTime(uint64_t clock) {
    struct Time time = {.parts = -1};
    return linuxCall3(SYS_clock_gettime, clock, address(&time), 0) == 0 ? nanoseconds(time) : -1;
}

static int64_t vdsoTime(uint64_t clock) {
    struct Time time = {.parts = -1};
    return (int)callVdso(gettime, clock, &time) == 0 ? nanoseconds(time) : -1;
}

static uint64_t find(const char *name) {
    uint64_t function = vdsoFind(vdso, name);
    return function == 0 ? 0 : function - vdso;
}

// Both names of each function, the same code. No relocations (DT_RELA, DT_REL, DT_RELR): nobody would apply them.
static int checkLibrary(void) {
    const struct VdsoHeader *header = (const struct VdsoHeader *)vdso;
    if (vdso == 0 || vdso % PAGE != 0 || *(const uint32_t *)vdso != 0x464c457f || header->type != 3) {
        return 1;
    }
    const struct VdsoProgramHeader *load = (const struct VdsoProgramHeader *)(vdso + header->programHeaders);
    // The mapping holds the whole file, whose last part is its section headers.
    uint64_t fileSize = header->sections + (uint64_t)header->sectionHeaderSize * header->sectionHeaderCount;
    vdsoSize = (fileSize + PAGE - 1) & ~(PAGE - 1);
    if (load->type != 1 || load->flags != 5 || load->offset != 0 || load->address != 0) {
        return 2;
    }
    if (header->ident[SPARE_BYTE] != 0) {
        return 3;
    }
    gettime = find("__vdso_clock_gettime");
    getres = find("__vdso_clock_getres");
    getTimeOfDay = find("__vdso_gettimeofday");
    getSeconds = find("__vdso_time");
    if (gettime == 0 || getres == 0 || getTimeOfDay == 0 || getSeconds == 0 || find("clock_gettime") != gettime ||
        find("clock_getres") != getres || find("gettimeofday") != getTimeOfDay || find("time") != getSeconds) {
        return 4;
    }
    getCore = find("__vdso_getcpu");
    getRandom = find("__vdso_getrandom");
    if (getCore == 0 || getRandom == 0 || find("getcpu") != getCore || find("getrandom") != getRandom) {
        return 23;
    }
    return vdsoDynamic(vdso, 7) != 0 || vdsoDynamic(vdso, 17) != 0 || vdsoDynamic(vdso, 36) != 0 ? 5 : 0;
}

// Each clock by the library, never behind the system call before it nor ahead of the one after.
static int checkClocks(void) {
    static const uint8_t CLOCKS[] = {0, 1, 4, 5, 6, 7, 11};
    for (unsigned round = 0; round < 100; round++) {
        for (size_t index = 0; index < sizeof CLOCKS; index++) {
            int64_t before = calledTime(CLOCKS[index]);
            int64_t between = vdsoTime(CLOCKS[index]);
            if (before <= 0 || between < before || between > calledTime(CLOCKS[index])) {
                return 6;
            }
        }
    }
    return 0;
}

static int checkOldCalls(void) {
    struct Time day = {.parts = -1};
    int32_t zone[2] = {-1, -1};
    int64_t seconds = 0;
    int64_t before = calledTime(0);
    if ((int)callVdso(getTimeOfDay, address(&day), zone) != 0 || zone[0] != 0 || zone[1] != 0 || day.parts < 0 ||
        day.parts >= 1'000'000) {
        return 7;
    }
    int64_t told = day.seconds * SECOND + day.parts * 1000;
    if (told < before - before % 1000 || told > calledTime(0) || (int)callVdso(getTimeOfDay, 0, nullptr) != 0) {
        return 8;
    }
    int64_t answer = callVdso(getSeconds, address(&seconds), nullptr);
    if (answer != seconds || answer < before / SECOND || answer > calledTime(0) / SECOND ||
        callVdso(getSeconds, 0, nullptr) < answer) {
        return 9;
    }
    return 0;
}

// What the library leaves to the system call, and the resolution, which it knows.
static int checkFallback(void) {
    struct Time time = {};
    int64_t before = calledTime(THREAD_CPU);
    int64_t between = vdsoTime(THREAD_CPU);
    if (!madeSystemCall() || between < before || between > calledTime(THREAD_CPU)) {
        return 10;
    }
    if ((int)callVdso(gettime, REMOVED_CLOCK, &time) != -EINVAL ||
        (int)callVdso(gettime, (uint32_t)-1, &time) != -EINVAL ||
        (int)callVdso(getres, REMOVED_CLOCK, &time) != -EINVAL) {
        return 11;
    }
    if ((int)callVdso(getres, 6, &time) != 0 || madeSystemCall() || time.seconds != 0 || time.parts != 1 ||
        (int)callVdso(getres, 1, nullptr) != 0) {
        return 12;
    }
    return 0;
}

// The boot test runs this on CPU 1 alone, so a 0 from a register never set shows.
static int checkCore(void) {
    uint32_t called[2] = {7, 7};
    uint32_t told[3] = {7, 7, 7};
    if (linuxCall3(SYS_getcpu, address(&called[0]), address(&called[1]), 0) != 0 || called[0] != 1 || called[1] != 0) {
        return 24;
    }
    if (callVdso(getCore, address(&told[0]), &told[1]) != 0 || madeSystemCall() || told[0] != 1 || told[1] != 0 ||
        told[2] != 7) {
        return 25;
    }
    told[0] = 7;
    told[1] = 7;
    if (callVdso(getCore, 0, nullptr) != 0 || callVdso(getCore, address(&told[0]), nullptr) != 0 || told[0] != 1 ||
        callVdso(getCore, 0, &told[1]) != 0 || told[1] != 0) {
        return 26;
    }
    return linuxCall3(SYS_getcpu, vdso, 0, 0) != -EFAULT ? 27 : 0;
}

static unsigned char randomBytes[8192 + 64];

static int64_t drawRandom(struct RandomState *state, void *to, uint64_t size) {
    return callVdso5(getRandom, address(to), size, 0, address(state), STATE_SIZE);
}

static bool allAre(const unsigned char *bytes, size_t size, unsigned char value) {
    for (size_t index = 0; index < size; index++) {
        if (bytes[index] != value) {
            return false;
        }
    }
    return true;
}

// Each size written whole and not a byte past it: no 8 bytes left as they were, nor the same as the 8 before.
static bool drawsWhole(struct RandomState *state, size_t size) {
    for (size_t index = 0; index < sizeof randomBytes; index++) {
        randomBytes[index] = 0xcc;
    }
    if (drawRandom(state, randomBytes, size) != (int64_t)size ||
        !allAre(randomBytes + size, sizeof randomBytes - size, 0xcc)) {
        return false;
    }
    uint64_t last = 0xcccccccccccccccc;
    for (size_t at = 0; at + 8 <= size; at += 8) {
        uint64_t word = *(const uint64_t *)(randomBytes + at);
        if (word == last || word == 0 || word == 0xcccccccccccccccc) {
            return false;
        }
        last = word;
    }
    return true;
}

// A key of zeros put in the state gives RFC 8439's stream for it (appendix A.1, vectors 1 and 2), 8 bytes taken from
// the batch, then the rest; those handed out are zeroed, and the key is replaced by the second block's end. False, too,
// when the kernel reseeded meanwhile.
static bool knownStream(struct RandomState *state) {
    static const unsigned char FIRST[] = {0x76, 0xb8, 0xe0, 0xad, 0xa0, 0xf1, 0x3d, 0x90,
                                          0x40, 0x5d, 0x6a, 0xe5, 0x53, 0x86, 0xbd, 0x28};
    static const unsigned char SECOND[] = {0x9f, 0x07, 0xe7, 0xbe, 0x55, 0x51, 0x38, 0x7a};
    for (size_t index = 0; index < sizeof state->key; index++) {
        state->key[index] = 0;
    }
    state->used = STATE_BATCH;
    drawRandom(state, randomBytes, 5);
    if (drawMadeSystemCall() || state->used != 5 || !allAre(state->batch, 5, 0) || allAre(state->key, 32, 0)) {
        return false;
    }
    drawRandom(state, randomBytes + 5, 67);
    for (size_t index = 0; index < sizeof FIRST; index++) {
        if (randomBytes[index] != FIRST[index]) {
            return false;
        }
    }
    for (size_t index = 0; index < sizeof SECOND; index++) {
        if (randomBytes[64 + index] != SECOND[index]) {
            return false;
        }
    }
    return !drawMadeSystemCall() && allAre(state->batch, 72, 0) && state->used == 72 && state->inUse == 0;
}

// Draws that made a system call, of 100. The kernel may reseed in between, each second this early.
static unsigned countCalls(struct RandomState *state) {
    unsigned calls = 0;
    for (unsigned round = 0; round < 100; round++) {
        uint32_t word;
        drawRandom(state, &word, sizeof word);
        calls += drawMadeSystemCall() ? 1 : 0;
    }
    return calls;
}

static struct RandomState *mapState(void) {
    uint32_t needs[17] = {[3] = 7, [15] = 7, [16] = 7};
    if (callVdso5(getRandom, 0, 0, 0, address(needs), UINT64_MAX) != 0 || needs[0] != STATE_SIZE ||
        needs[1] != (PROT_READ | PROT_WRITE) || needs[2] != MAP_DROPPABLE_ANONYMOUS || needs[3] != 0 ||
        needs[15] != 0 || needs[16] != 7) {
        return nullptr;
    }
    long mapped = linuxCall6(SYS_mmap, 0, 2 * PAGE, needs[1], needs[2], (uint64_t)-1, 0);
    return mapped < 0 ? nullptr : (struct RandomState *)mapped;
}

// A new key when the state is empty, is from another generation, or was dropped; none otherwise.
static int checkRandomKeys(struct RandomState *state) {
    uint64_t word = 0;
    if (drawRandom(state, &word, sizeof word) != sizeof word || !drawMadeSystemCall() || word == 0 ||
        state->generation == 0 || state->inUse != 0) {
        return 29;
    }
    if (countCalls(state) > 20) {
        return 30;
    }
    state->generation--;
    if (drawRandom(state, &word, sizeof word) != sizeof word || !drawMadeSystemCall() || state->used != sizeof word) {
        return 31;
    }
    if (linuxCall3(SYS_madvise, address(state), PAGE, MADV_DONTNEED) != 0 || state->generation != 0 ||
        drawRandom(state, &word, sizeof word) != sizeof word || !drawMadeSystemCall() || allAre(state->key, 32, 0)) {
        return 32;
    }
    return 0;
}

static int checkRandomBytes(struct RandomState *state) {
    static const uint16_t SIZES[] = {1, 3, 7, 8, 13, 95, 96, 97, 127, 128, 129, 223, 224, 225, 256, 1000, 8191};
    for (size_t index = 0; index < sizeof SIZES / sizeof SIZES[0]; index++) {
        if (!drawsWhole(state, SIZES[index])) {
            return 33;
        }
    }
    return knownStream(state) || knownStream(state) || knownStream(state) ? 0 : 34;
}

// What goes to the system call, and Linux's order of refusals: a state over a page's end first, then the flags, then
// a size of 0.
static int checkRandomRefusals(struct RandomState *state) {
    uint64_t word = 0;
    struct RandomState *split = (struct RandomState *)(address(state) + PAGE - STATE_SIZE + 8);
    if (drawRandom(split, &word, sizeof word) != -EFAULT || drawMadeSystemCall() ||
        drawRandom(split, &word, 0) != -EFAULT ||
        drawRandom((struct RandomState *)(address(state) + PAGE - STATE_SIZE), &word, sizeof word) != sizeof word) {
        return 35;
    }
    if (callVdso5(getRandom, address(&word), 0, 8, address(state), STATE_SIZE) != -EINVAL) {
        return 36;
    }
    if (drawRandom(state, &word, 0) != 0 || drawMadeSystemCall()) {
        return 37;
    }
    word = 0;
    if (callVdso5(getRandom, address(&word), sizeof word, 0, address(state), STATE_SIZE - 1) != sizeof word ||
        !drawMadeSystemCall() || word == 0) {
        return 38;
    }
    state->inUse = 1;
    unsigned char used = state->used;
    word = 0;
    if (drawRandom(state, &word, sizeof word) != sizeof word || !drawMadeSystemCall() || word == 0 ||
        state->used != used || state->inUse != 1) {
        return 39;
    }
    state->inUse = 0;
    return 0;
}

// A state no longer of the kernel's generation when a draw ends, as one dropped meanwhile: the bytes are put right over
// its generation, so both tries are thrown away and the system call answers.
static int checkRandomLostState(struct RandomState *state) {
    uint64_t word;
    drawRandom(state, &word, sizeof word);
    if (drawRandom(state, (void *)&state->generation, sizeof state->generation) != sizeof state->generation ||
        !drawMadeSystemCall() || state->inUse != 0) {
        return 40;
    }
    return drawRandom(state, &word, sizeof word) != sizeof word || !drawMadeSystemCall() ? 41 : 0;
}

static int checkRandom(void) {
    struct RandomState *state = mapState();
    if (state == nullptr) {
        return 28;
    }
    int failed = checkRandomKeys(state);
    failed = failed != 0 ? failed : checkRandomBytes(state);
    failed = failed != 0 ? failed : checkRandomRefusals(state);
    return failed != 0 ? failed : checkRandomLostState(state);
}

// RDPID's first bytes where the image's entry point says the core's number is read.
static bool readsCoreByRdpid(void) {
    const unsigned char *place = (const unsigned char *)(vdso + ((const struct VdsoHeader *)vdso)->entry);
    return place[0] == 0xf3 && place[1] == 0x0f && place[2] == 0xc7;
}

// The clock's page never writable nor code, for the program or the kernel writing for it.
static int checkDataPage(void) {
    uint64_t data = vdso - PAGE;
    if (linuxCall3(SYS_mprotect, data, PAGE, PROT_READ | PROT_WRITE) != -EACCES ||
        linuxCall3(SYS_mprotect, data, PAGE, PROT_READ | PROT_EXEC) != -EACCES) {
        return 13;
    }
    return linuxCall3(SYS_clock_gettime, 1, data, 0) != -EFAULT || linuxCall3(SYS_clock_gettime, 1, vdso, 0) != -EFAULT
               ? 14
               : 0;
}

// The library written to: a copy of this program's, gone with MADV_DONTNEED; written again, for the next program to not
// find. Both mappings dropped come back.
static int checkCopy(void) {
    volatile unsigned char *spare = (volatile unsigned char *)(vdso + SPARE_BYTE);
    if (linuxCall3(SYS_mprotect, vdso, vdsoSize, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) {
        return 15;
    }
    *spare = 1;
    if (*spare != 1 || vdsoTime(1) <= 0) {
        return 16;
    }
    if (linuxCall3(SYS_madvise, vdso - PAGE, PAGE + vdsoSize, MADV_DONTNEED) != 0 || *spare != 0 || vdsoTime(1) <= 0) {
        return 17;
    }
    *spare = 1;
    return 0;
}

// The library's fallback, "syscall; ret", jumped into with a call of our own: 0 when there is none.
static uint64_t findSystemCall(void) {
    const unsigned char *bytes = (const unsigned char *)vdso;
    for (uint64_t at = 0; at + 3 <= vdsoSize; at++) {
        if (bytes[at] == 0x0f && bytes[at + 1] == 0x05 && bytes[at + 2] == 0xc3) {
            return vdso + at;
        }
    }
    return 0;
}

// Moved as CRIU moves it, the clock's page first; the library by its own syscall instruction, which returns to where it
// went (Linux's vdso_fix_landing).
static int checkMove(void) {
    long room = linuxCall6(SYS_mmap, 0, PAGE + vdsoSize, PROT_READ, MAP_PRIVATE_ANONYMOUS, (uint64_t)-1, 0);
    uint64_t systemCall = findSystemCall();
    if (room < 0 || systemCall == 0) {
        return 18;
    }
    uint64_t to = (uint64_t)room;
    if (linuxCall6(SYS_mremap, vdso - PAGE, PAGE, PAGE, MREMAP_MOVE_FIXED, to, 0) != room) {
        return 19;
    }
    register uint64_t r10 __asm__("r10") = MREMAP_MOVE_FIXED;
    register uint64_t r8 __asm__("r8") = to + PAGE;
    long result = SYS_mremap;
    __asm__ volatile("sub $128, %%rsp; call *%[call]; add $128, %%rsp"
                     : "+a"(result)
                     : [call] "b"(systemCall), "D"(vdso), "S"(vdsoSize), "d"(vdsoSize), "r"(r10), "r"(r8)
                     : "rcx", "r11", "memory", "cc");
    if (result != (long)(to + PAGE)) {
        return 20;
    }
    vdso = to + PAGE;
    return checkClocks() != 0 ? 21 : 0;
}

int programCheck(uint64_t *stack, uint64_t, uint64_t) {
    vdso = vdsoAddress(stack);
    int (*const checks[])(void) = {checkLibrary, checkClocks,   checkOldCalls, checkFallback, checkCore,
                                   checkRandom,  checkDataPage, checkCopy,     checkMove};
    for (size_t index = 0; index < sizeof checks / sizeof checks[0]; index++) {
        int failed = checks[index]();
        if (failed != 0) {
            return failed;
        }
    }
    if (readsCoreByRdpid()) {
        linuxWrite(1, address(BY_RDPID), sizeof BY_RDPID - 1);
    } else {
        linuxWrite(1, address(BY_GDT), sizeof BY_GDT - 1);
    }
    vdsoTime(1);
    if (madeSystemCall()) {
        linuxWrite(1, address(BY_CALL), sizeof BY_CALL - 1);
    } else {
        linuxWrite(1, address(BY_TSC), sizeof BY_TSC - 1);
    }
    *(volatile uint64_t *)(vdso - PAGE) = 0;
    return 22;
}
