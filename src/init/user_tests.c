// The boot's user-mode tests (init/user_tests.h).
#include "init/user_tests.h"

#include "arch/cpu.h"
#include "arch/paging.h"
#include "arch/segments.h"
#include "arch/syscall.h"
#include "arch/user_access.h"
#include "init/speculation.h"
#include "init/test_wait.h"
#include "irq/apic.h"
#include "irq/nmi.h"
#include "irq/user_fault.h"
#include "lib/errno.h"
#include "lib/memory.h"
#include "log/log.h"
#include "log/panic.h"
#include "mm/layout.h"
#include "proc/kernel_exec.h"
#include "proc/process.h"
#include "sched/kernel_sched.h"
#include "smp/kernel_backtrace.h"
#include "smp/kernel_stop.h"
#include "syscall/kernel_syscall.h"
#include "syscall/write.h"
#include "time/kernel_clock.h"

#include <stdint.h>

// The programs' bytes (init/user_programs.S).
extern const char userProgramSyscalls[];
extern const char userProgramSyscallsEnd[];
extern const char userProgramSpin[];
extern const char userProgramSpinFlag[];
extern const char userProgramSpinEnd[];
extern const char userProgramCalls[];
extern const char userProgramCallsFlag[];
extern const char userProgramCallsEnd[];
extern const char userProgramWishes[];
extern const char userProgramWishesFlag[];
extern const char userProgramWishesEnd[];
extern const char userProgramFpuDefaults[];
extern const char userProgramFpuDefaultsEnd[];
extern const char userProgramFpuKeep[];
extern const char userProgramFpuKeepEnd[];
extern const char userProgramSegmentsKeep[];
extern const char userProgramSegmentsKeepEnd[];
extern const char userProgramInvalid[];
extern const char userProgramInvalidEnd[];
extern const char userProgramPrivileged[];
extern const char userProgramPrivilegedEnd[];
extern const char userProgramKernelRead[];
extern const char userProgramKernelReadEnd[];
extern const char userProgramBreak[];
extern const char userProgramBreakEnd[];
extern const char userProgramDebug[];
extern const char userProgramDebugEnd[];
extern const char userProgramDivide[];
extern const char userProgramDivideEnd[];

// Where a program's code goes, Linux's old static start; a data page its threads share (the turn of
// userProgramFpuKeep); a stack a thread, each a page, the first the last user page, the second two pages below it.
static constexpr uint64_t USER_CODE = 0x400000;
static constexpr uint64_t USER_DATA = 0x600000;
static constexpr uint64_t USER_STACK = USER_SPACE_END - PAGE_SIZE;
static constexpr uint64_t USER_STACK_SECOND = USER_STACK - 2 * PAGE_SIZE;
static constexpr uint64_t ENTRY_NMIS_GAP_NS = 20'000;
// The core the programs run on: not the boot core, which waits for them.
static constexpr unsigned USER_CORE = 1;

// A thread's first RDI, RSI and RDX; every other register starts zero.
struct ProgramArguments {
    uint64_t rdi;
    uint64_t rsi;
    uint64_t rdx;
};

// A program's thread on USER_CORE, held, and its code page's bytes as the kernel reaches them.
struct Program {
    struct Thread *thread;
    unsigned char *code;
};

// The bytes of space's page at address, as the kernel reaches them.
static unsigned char *pageBytes(const struct AddressSpaceMemory *memory, const struct AddressSpace *space,
                                uint64_t address) {
    struct PageTranslation translation = {};
    if (pageTableTranslate(memory->tables, space->root, address, &translation) != 0) {
        panic("test-user: the program's page is not mapped");
    }
    return directMapAddress(translation.physical);
}

// A space holding the program on a page for reading and running, the data page and the two stacks; the code written
// through the direct map, as the kernel never writes a user page through its user address (SMAP).
static struct AddressSpace *spaceFor(const struct AddressSpaceMemory *memory, const char *code, const char *end,
                                     unsigned char **page) {
    size_t size = (size_t)(end - code);
    struct AddressSpace *space = nullptr;
    uint64_t data = PAGE_WRITE | PAGE_NO_EXECUTE;
    if (size > PAGE_SIZE || addressSpaceCreate(memory, &space) != 0 ||
        addressSpaceMapZeroed(space, USER_CODE, PAGE_SIZE, 0) != 0 ||
        addressSpaceMapZeroed(space, USER_DATA, PAGE_SIZE, data) != 0 ||
        addressSpaceMapZeroed(space, USER_STACK, PAGE_SIZE, data) != 0 ||
        addressSpaceMapZeroed(space, USER_STACK_SECOND, PAGE_SIZE, data) != 0) {
        panic("test-user: no memory for a program");
    }
    *page = pageBytes(memory, space, USER_CODE);
    memcpy(*page, code, size);
    return space;
}

// A thread of space started at the program's start with its stack's top at stackTop, held for waitForExit.
static struct Thread *startThread(struct AddressSpace *space, uint64_t stackTop, struct ProgramArguments arguments) {
    struct Thread *thread = userThreadCreateOn(USER_CORE, space, USER_CODE, stackTop, "test-user");
    if (thread == nullptr) {
        panic("test-user: no thread on CPU %u", USER_CORE);
    }
    struct InterruptFrame *frame = threadUserFrame(thread);
    frame->rdi = arguments.rdi;
    frame->rsi = arguments.rsi;
    frame->rdx = arguments.rdx;
    threadGet(thread);
    threadWakeNew(thread);
    return thread;
}

// One thread running the program in a space of its own.
static struct Program startProgram(const struct AddressSpaceMemory *memory, const char *code, const char *end,
                                   struct ProgramArguments arguments) {
    unsigned char *page = nullptr;
    struct AddressSpace *space = spaceFor(memory, code, end, &page);
    struct Thread *thread = startThread(space, USER_STACK + PAGE_SIZE, arguments);
    addressSpacePut(space);
    return (struct Program){.thread = thread, .code = page};
}

// Its exit code, once it ended; the thread let go.
static int waitForExit(struct Program program) {
    uint64_t deadline = clockNow() + TEST_WAIT_NS;
    while (__atomic_load_n(&program.thread->state, __ATOMIC_ACQUIRE) != THREAD_DEAD) {
        if (clockNow() > deadline) {
            panic("test-user: the program never exited");
        }
        cpuRelax();
    }
    int exitCode = program.thread->exitCode;
    threadPut(program.thread);
    return exitCode;
}

static int runProgram(const struct AddressSpaceMemory *memory, const char *code, const char *end, uint64_t argument) {
    return waitForExit(startProgram(memory, code, end, (struct ProgramArguments){.rdi = argument}));
}

// A word of the kernel's data: mapped, for the kernel alone.
static uint64_t kernelWord;

static void syscallsKept(const struct AddressSpaceMemory *memory) {
    int exitCode = runProgram(memory, userProgramSyscalls, userProgramSyscallsEnd, 0);
    if (exitCode != 0) {
        panic("test-user: the program's check %d failed (exit code 0x%x)", exitCode >> 8, (unsigned)exitCode);
    }
    logInfo("test-user: unknown calls and -1 were -ENOSYS, sched_yield 0, every register kept; exit(0)");
}

// In whatever context the core came into the kernel by: a thread switched to runs with what that entry left.
static void checkIbrs(const char *where) {
    if (!speculationIbrsHeld()) {
        panic("test-user: IBRS off in the kernel, %s", where);
    }
}

static unsigned char *spinFlag;
static bool releaserRan;

// On the spinner's core: it can only run if the spinner was preempted in user mode.
static void releaseSpinner(void *) {
    checkIbrs("after an interrupt from user mode");
    __atomic_store_n(&releaserRan, true, __ATOMIC_RELAXED);
    __atomic_store_n((uint64_t *)spinFlag, 1, __ATOMIC_RELEASE);
}

// The spinner never enters the kernel: the slice's timer, an interrupt from user mode, hands its core to the
// releaser; NMIs reach it in user mode meanwhile. With FSGSBASE its GS base is a kernel address, which no entry may
// take for the kernel's own.
static void preemptedInUserMode(const struct AddressSpaceMemory *memory) {
    struct ProgramArguments arguments = {.rdi = segmentsFsGsBase ? (uintptr_t)&kernelWord : 0,
                                         .rsi = speculationIbrsTestUserValue()};
    struct Program spinner = {};
    struct AddressSpace *space = spaceFor(memory, userProgramSpin, userProgramSpinEnd, &spinner.code);
    const uint32_t *running = (const uint32_t *)pageBytes(memory, space, USER_DATA);
    spinner.thread = startThread(space, USER_STACK + PAGE_SIZE, arguments);
    spinFlag = spinner.code + (userProgramSpinFlag - userProgramSpin);
    // Until it says it runs, so the backtrace's NMI finds it in user mode.
    uint64_t deadline = clockNow() + TEST_WAIT_NS;
    while (__atomic_load_n(running, __ATOMIC_ACQUIRE) == 0) {
        if (clockNow() > deadline) {
            panic("test-user: the spinner never ran");
        }
        cpuRelax();
    }
    addressSpacePut(space);
    if (!smpBacktraceAll()) {
        panic("test-user: no NMI backtrace taken");
    }
    struct Thread *releaser = threadCreateOn(USER_CORE, releaseSpinner, nullptr, "test-release");
    if (releaser == nullptr) {
        panic("test-user: no thread on CPU %u", USER_CORE);
    }
    threadWakeNew(releaser);
    int exitCode = waitForExit(spinner);
    if (exitCode != 0 || !__atomic_load_n(&releaserRan, __ATOMIC_RELAXED)) {
        panic("test-user: the spinner ended with 0x%x", (unsigned)exitCode);
    }
    logInfo("test-user: a spinner never entering the kernel was preempted on CPU %u, an NMI taken in user mode",
            USER_CORE);
    if (segmentsFsGsBase) {
        logInfo("test-user: the spinner's GS base, a kernel address, kept through it");
    }
}

// The NMIs USER_CORE took for the test, and those of them that came at the syscall entry's first instruction and after
// the isolated exit's switch: the kernel's code on the program's table.
static bool entryNmisWanted;
static unsigned entryNmisTaken;
static unsigned entryNmisFirst;
static unsigned entryNmisLast;
static constexpr unsigned ENTRY_NMIS_EACH = 5;

static int takeEntryNmi(enum NmiType, struct InterruptFrame *frame) {
    if (thisCoreNumber() != USER_CORE || !__atomic_load_n(&entryNmisWanted, __ATOMIC_ACQUIRE)) {
        return NMI_DONE;
    }
    checkIbrs("in an NMI");
    bool first = frame->rip == (uintptr_t)(entryIsolated ? syscallEntryIsolated : syscallEntry);
    bool last = frame->rip >= (uintptr_t)syscallExitSwitched && frame->rip < (uintptr_t)syscallExitSwitchedEnd;
    __atomic_add_fetch(&entryNmisFirst, first, __ATOMIC_RELAXED);
    __atomic_add_fetch(&entryNmisLast, last, __ATOMIC_RELAXED);
    __atomic_add_fetch(&entryNmisTaken, 1, __ATOMIC_RELEASE);
    return NMI_HANDLED;
}

static bool entryNmisEnough(void) {
    return __atomic_load_n(&entryNmisFirst, __ATOMIC_RELAXED) >= ENTRY_NMIS_EACH &&
           (!entryIsolated || __atomic_load_n(&entryNmisLast, __ATOMIC_RELAXED) >= ENTRY_NMIS_EACH);
}

// One at a time until enough came where the entries are halfway. The next is sent only once the program has run on: one
// already waiting would come before its first instruction, and leave by an exit of its own that hides what the one
// before left wrong. The gap varies, so the sends do not fall in step with the calls.
static void nmisInTheEntries(const struct AddressSpaceMemory *memory) {
    static struct NmiAction action = {.handler = takeEntryNmi, .name = "test-user"};
    nmiRegister(&nmiHandlers, NMI_LOCAL, &action, false);
    struct Program caller = startProgram(memory, userProgramCalls, userProgramCallsEnd,
                                         (struct ProgramArguments){.rsi = speculationIbrsTestUserValue()});
    __atomic_store_n(&entryNmisWanted, true, __ATOMIC_RELEASE);
    uint64_t deadline = clockNow() + TEST_WAIT_NS;
    unsigned sent = 0;
    // A program that ended early, its exit code saying why, makes no more calls to wait for.
    while (!entryNmisEnough() && __atomic_load_n(&caller.thread->state, __ATOMIC_ACQUIRE) != THREAD_DEAD) {
        uint64_t next = clockNow() + ENTRY_NMIS_GAP_NS + sent % 16 * 1000;
        while (clockNow() < next) {
            cpuRelax();
        }
        apicSendNmi(smpCoresKnown().apicIds[USER_CORE]);
        sent++;
        while (__atomic_load_n(&entryNmisTaken, __ATOMIC_ACQUIRE) != sent) {
            if (clockNow() > deadline) {
                panic("test-user: %u of %u NMIs taken, %u at the entry's start, %u at the exit's end", entryNmisTaken,
                      sent, entryNmisFirst, entryNmisLast);
            }
            cpuRelax();
        }
    }
    __atomic_store_n(&entryNmisWanted, false, __ATOMIC_RELEASE);
    __atomic_store_n((uint64_t *)(caller.code + (userProgramCallsFlag - userProgramCalls)), 1, __ATOMIC_RELEASE);
    int exitCode = waitForExit(caller);
    if (exitCode != 0) {
        panic("test-user: a call among NMIs went wrong (exit code 0x%x)", (unsigned)exitCode);
    }
    logInfo("test-user: NMIs at a program making calls: enough at the entry's start%s; %u sent, %u and %u there",
            entryIsolated ? " and the exit's end, on its own table" : "", sent, entryNmisFirst, entryNmisLast);
}

static constexpr unsigned IBRS_YIELDS = 1000;
static bool ibrsYieldsDone;

static void checkIbrsOverYields(void *) {
    for (unsigned turn = 0; turn < IBRS_YIELDS; turn++) {
        checkIbrs("in a system call");
        threadYield();
    }
    __atomic_store_n(&ibrsYieldsDone, true, __ATOMIC_RELEASE);
}

// A kernel thread sharing the core with a program that only yields: it runs inside the program's system calls.
static void ibrsInSystemCalls(const struct AddressSpaceMemory *memory) {
    uint32_t userValue = speculationIbrsTestUserValue();
    struct Program caller =
        startProgram(memory, userProgramCalls, userProgramCallsEnd, (struct ProgramArguments){.rsi = userValue});
    struct Thread *checker = threadCreateOn(USER_CORE, checkIbrsOverYields, nullptr, "test-ibrs");
    if (checker == nullptr) {
        panic("test-user: no thread on CPU %u", USER_CORE);
    }
    threadWakeNew(checker);
    uint64_t deadline = clockNow() + TEST_WAIT_NS;
    while (!__atomic_load_n(&ibrsYieldsDone, __ATOMIC_ACQUIRE)) {
        if (clockNow() > deadline) {
            panic("test-user: the thread checking IBRS never finished");
        }
        cpuRelax();
    }
    __atomic_store_n((uint64_t *)(caller.code + (userProgramCallsFlag - userProgramCalls)), 1, __ATOMIC_RELEASE);
    int exitCode = waitForExit(caller);
    if (exitCode != 0) {
        panic("test-user: IBRS on in user mode after a call (exit code 0x%x)", (unsigned)exitCode);
    }
    logInfo("test-user: IBRS on in system calls, interrupts and NMIs%s",
            userValue != 0 ? ", off in user mode, on a stand-in register" : "");
}

// DR7's bit for DR0 on for every thread (G0); the rest zero: at an instruction, before it runs.
static constexpr uint64_t DEBUG_CONTROL_FIRST = 1 << 1;
static bool breakpointSet;

static void setEntryBreakpoint(void *) {
    uint64_t address = (uintptr_t)(entryIsolated ? syscallEntryIsolated : syscallEntry);
    __asm__ volatile("mov %0, %%dr0\n\tmov %1, %%dr7" : : "r"(address), "r"(DEBUG_CONTROL_FIRST));
    __atomic_store_n(&breakpointSet, true, __ATOMIC_RELEASE);
}

void userTestEntryDebug(const struct AddressSpaceMemory *memory) {
    struct Thread *setter = threadCreateOn(USER_CORE, setEntryBreakpoint, nullptr, "test-debug");
    if (setter == nullptr) {
        panic("test-entry-debug: no thread on CPU %u", USER_CORE);
    }
    threadWakeNew(setter);
    while (!__atomic_load_n(&breakpointSet, __ATOMIC_ACQUIRE)) {
        cpuRelax();
    }
    int exitCode = runProgram(memory, userProgramSyscalls, userProgramSyscallsEnd, 0);
    panic("test-entry-debug: FAIL: the program went on to exit code 0x%x", (unsigned)exitCode);
}

// Each copy the kernel thread in a program's space makes, from where, and the bytes it must leave uncopied.
static const struct {
    const char *name;
    uint64_t from;
    size_t left;
} COPIES[] = {
    {.name = "a mapped page", .from = USER_DATA, .left = 0},
    // Its last 8 bytes, then the page after it, unmapped: the fault partway, its fixup, the rest zeroed.
    {.name = "a page's end", .from = USER_DATA + PAGE_SIZE - 8, .left = 8},
    {.name = "an unmapped page", .from = 0x10000, .left = 16},
    {.name = "the kernel's data", .from = (uintptr_t)&kernelWord, .left = 16},
};
static constexpr size_t COPY_COUNT = sizeof(COPIES) / sizeof(COPIES[0]);
static constexpr size_t COPY_SIZE = 16;

static size_t copiesLeft[COPY_COUNT];
static unsigned char copied[COPY_COUNT][COPY_SIZE];
static bool copiesDone;

// The tty's writes over the data page's end (syscall/write.h): one whole chunk then a fault, and a fault in the first.
static constexpr uint64_t TTY_WHOLE_FIRST = USER_DATA + PAGE_SIZE - TTY_WRITE_CHUNK - 8;
static constexpr uint64_t TTY_FAULT_FIRST = USER_DATA + PAGE_SIZE - 8;
static unsigned char ttyWritten[TTY_WRITE_CHUNK + 16];
static size_t ttyWrittenLength;
static int64_t ttyWholeFirst;
static int64_t ttyFaultFirst;

static void captureWrite(void *, const char *text, size_t length) {
    if (ttyWrittenLength + length <= sizeof(ttyWritten)) {
        memcpy(ttyWritten + ttyWrittenLength, text, length);
    }
    ttyWrittenLength += length;
}

static int64_t ttyWrite(uint64_t from, size_t size) {
    const struct IoVector buffer = {.base = from, .length = size};
    struct UserIterator iterator = {.vector = &buffer, .left = size};
    return ttyWriteFromUser(&iterator, captureWrite, nullptr);
}

static void copyEach(void *) {
    for (size_t index = 0; index < COPY_COUNT; index++) {
        memset(copied[index], 0xcc, COPY_SIZE);
        copiesLeft[index] = copyFromUser(copied[index], COPIES[index].from, COPY_SIZE);
    }
    ttyWholeFirst = ttyWrite(TTY_WHOLE_FIRST, TTY_WRITE_CHUNK + 16);
    ttyFaultFirst = ttyWrite(TTY_FAULT_FIRST, 16);
    __atomic_store_n(&copiesDone, true, __ATOMIC_RELEASE);
}

// Linux's iterate_tty_write: a fault after a whole chunk returns the chunk's bytes, one in the first -EFAULT; only
// whole chunks are written.
static void checkTtyWrites(void) {
    if (ttyWholeFirst != (int64_t)TTY_WRITE_CHUNK || ttyFaultFirst != -EFAULT || ttyWrittenLength != TTY_WRITE_CHUNK) {
        panic("test-user: tty writes over a page's end returned %lld and %lld, %zu bytes written",
              (long long)ttyWholeFirst, (long long)ttyFaultFirst, ttyWrittenLength);
    }
    for (size_t place = 0; place < TTY_WRITE_CHUNK; place++) {
        if (ttyWritten[place] != (unsigned char)(TTY_WHOLE_FIRST + place)) {
            panic("test-user: a tty write holds 0x%02x at %zu", ttyWritten[place], place);
        }
    }
}

// The bytes a copy must hold: the data page's own (each its offset's low byte), then zeros where it stopped.
static void checkCopy(size_t index) {
    size_t wanted = COPY_SIZE - COPIES[index].left;
    if (copiesLeft[index] != COPIES[index].left) {
        panic("test-user: a copy from %s left %zu bytes, not %zu", COPIES[index].name, copiesLeft[index],
              COPIES[index].left);
    }
    for (size_t place = 0; place < COPY_SIZE; place++) {
        unsigned char expected = place < wanted ? (unsigned char)(COPIES[index].from + place) : 0;
        if (copied[index][place] != expected) {
            panic("test-user: a copy from %s holds 0x%02x at %zu, not 0x%02x", COPIES[index].name, copied[index][place],
                  place, expected);
        }
    }
}

// Copies from user memory (arch/user_access.h) by a kernel thread in a program's space, as a system call makes them:
// a page fault in the copy goes on at its fixup instead of an oops.
static void copiesFromUser(const struct AddressSpaceMemory *memory) {
    unsigned char *code = nullptr;
    struct AddressSpace *space = spaceFor(memory, userProgramSyscalls, userProgramSyscalls, &code);
    struct PageTranslation translation = {};
    if (pageTableTranslate(memory->tables, space->root, USER_DATA, &translation) != 0) {
        panic("test-user: the data page is not mapped");
    }
    unsigned char *data = directMapAddress(translation.physical);
    for (size_t place = 0; place < PAGE_SIZE; place++) {
        data[place] = (unsigned char)place;
    }
    struct Thread *thread = threadCreateOn(USER_CORE, copyEach, nullptr, "test-copy");
    if (thread == nullptr) {
        panic("test-user: no thread on CPU %u", USER_CORE);
    }
    threadSetSpace(thread, space);
    addressSpacePut(space);
    threadWakeNew(thread);
    uint64_t deadline = clockNow() + TEST_WAIT_NS;
    while (!__atomic_load_n(&copiesDone, __ATOMIC_ACQUIRE)) {
        if (clockNow() > deadline) {
            panic("test-user: the copying thread never finished");
        }
        cpuRelax();
    }
    for (size_t index = 0; index < COPY_COUNT; index++) {
        checkCopy(index);
    }
    logInfo("test-user: copies from user memory: whole; 8 of 16 bytes before an unmapped page, the rest zeroed");
    logInfo("test-user: none from an unmapped page or the kernel's data");
    checkTtyWrites();
    logInfo("test-user: tty writes over a page's end: a whole chunk before a fault, -EFAULT for one in the first");
}

// Each faulting program, the signal that must end it: Linux's for its exception.
static const struct {
    const char *name;
    const char *code;
    const char *end;
    int signal;
} FAULTS[] = {
    {.name = "invalid opcode", .code = userProgramInvalid, .end = userProgramInvalidEnd, .signal = 4},
    {.name = "cli", .code = userProgramPrivileged, .end = userProgramPrivilegedEnd, .signal = 11},
    {.name = "kernel read", .code = userProgramKernelRead, .end = userProgramKernelReadEnd, .signal = 11},
    {.name = "int3", .code = userProgramBreak, .end = userProgramBreakEnd, .signal = 5},
    {.name = "int1", .code = userProgramDebug, .end = userProgramDebugEnd, .signal = 5},
    {.name = "divide by zero", .code = userProgramDivide, .end = userProgramDivideEnd, .signal = 8},
};

static void faultsEndTheThread(const struct AddressSpaceMemory *memory) {
    for (size_t index = 0; index < sizeof(FAULTS) / sizeof(FAULTS[0]); index++) {
        int exitCode = runProgram(memory, FAULTS[index].code, FAULTS[index].end, (uintptr_t)&kernelWord);
        if (exitCode != FAULTS[index].signal) {
            panic("test-user: the %s program ended with 0x%x, not signal %d", FAULTS[index].name, (unsigned)exitCode,
                  FAULTS[index].signal);
        }
    }
    logInfo("test-user: %zu faulting programs ended by Linux's signals, the kernel unharmed",
            sizeof(FAULTS) / sizeof(FAULTS[0]));
}

// A fresh thread starts in Linux's init state, before and after other threads changed the core's registers.
static void fpuDefaults(const struct AddressSpaceMemory *memory) {
    int exitCode = runProgram(memory, userProgramFpuDefaults, userProgramFpuDefaultsEnd, 0);
    if (exitCode != 0) {
        panic("test-user: a new thread's %s was not Linux's", exitCode >> 8 == 1 ? "FCW" : "MXCSR");
    }
}

// MXCSR's rounding toward minus infinity, so the two threads' differ.
static constexpr uint64_t MXCSR_ROUND_DOWN = 0x3f80;
static constexpr uint64_t MXCSR_DEFAULT = 0x1f80;

// Two threads of one space on one core take 1000 turns each, passed by a shared word, each keeping its own registers,
// what: every turn comes after a switch away and back, the one leaving saved, the one arriving loaded. Turns, not plain
// yields: a yield may pick the yielding thread again.
static void keptOverTurns(const struct AddressSpaceMemory *memory, const char *code, const char *end,
                          const struct ProgramArguments arguments[2], const char *what) {
    unsigned char *page = nullptr;
    struct AddressSpace *space = spaceFor(memory, code, end, &page);
    struct Program first = {.thread = startThread(space, USER_STACK + PAGE_SIZE, arguments[0])};
    struct Program second = {.thread = startThread(space, USER_STACK_SECOND + PAGE_SIZE, arguments[1])};
    addressSpacePut(space);
    int firstCode = waitForExit(first);
    int secondCode = waitForExit(second);
    if (firstCode != 0 || secondCode != 0) {
        panic("test-user: %s registers changed over the turns (exit codes 0x%x, 0x%x)", what, (unsigned)firstCode,
              (unsigned)secondCode);
    }
}

// The bases are only compared, never read through; the second thread's GS base is a kernel address where the program
// can write one itself.
static void segmentsKept(const struct AddressSpaceMemory *memory) {
    const struct ProgramArguments arguments[2] = {
        {.rdi = 0x111000, .rsi = 0x7fffffffefff, .rdx = 0},
        {.rdi = segmentsFsGsBase ? 0x222000 : 0, .rsi = segmentsFsGsBase ? (uintptr_t)&kernelWord : 0, .rdx = 1},
    };
    keptOverTurns(memory, userProgramSegmentsKeep, userProgramSegmentsKeepEnd, arguments, "segment");
    logInfo("test-user: two threads kept their selectors and FS and GS bases over 1000 turns each, FSGSBASE %s",
            segmentsFsGsBase ? "on" : "off");
}

static void fpuKept(const struct AddressSpaceMemory *memory) {
    const struct ProgramArguments arguments[2] = {
        {.rdi = 0x1111000000000000, .rsi = MXCSR_ROUND_DOWN, .rdx = 0},
        {.rdi = 0x2222000000000000, .rsi = MXCSR_DEFAULT, .rdx = 1},
    };
    keptOverTurns(memory, userProgramFpuKeep, userProgramFpuKeepEnd, arguments, "vector");
    logInfo("test-user: two threads kept their vector registers and MXCSR over 1000 turns each on one core");
}

// The strings tests/programs/stack_check.c expects after its name.
static const char *const ELF_ENVIRONMENT[] = {"HOME=/", "TERM=linux"};

// The module named name loaded as a program called by that name, with "hello" and "world".
static struct ExecImage loadModule(const struct BootInfo *info, const char *name) {
    const struct BootModule *module = bootModuleFind(info, name);
    if (module == nullptr) {
        panic("test-elf: the loader gave no module %s (%s)", name,
              info->moduleRefusal == nullptr ? "none dropped" : info->moduleRefusal);
    }
    const char *const arguments[] = {name, "hello", "world"};
    const struct ExecArguments execArguments = {
        .arguments = arguments,
        .argumentCount = sizeof arguments / sizeof arguments[0],
        .environment = ELF_ENVIRONMENT,
        .environmentCount = sizeof ELF_ENVIRONMENT / sizeof ELF_ENVIRONMENT[0],
        .fileName = name,
        .stackLimit = processLimit(RLIMIT_STACK).soft,
    };
    struct ExecImage image = {};
    int error = execLoad(execKernelContext(), directMapAddress(module->physical), module->size, &execArguments, &image);
    if (error != 0) {
        panic("test-elf: %s not loaded: error %d", name, error);
    }
    return image;
}

// The last program's ID: each next one's is higher, as IDs are not used again before they wrap.
static uint32_t lastProgramId;

// Its thread on USER_CORE, started at the entry with the stack pointer the load gave; the exit status expected.
static void runImageTo(const struct ExecImage *image, const char *name, int expected) {
    struct Thread *thread = userThreadCreateOn(USER_CORE, image->space, image->entry, image->stackPointer, name);
    if (thread == nullptr) {
        panic("test-elf: no thread on CPU %u", USER_CORE);
    }
    uint32_t id = thread->id;
    if (id <= lastProgramId || threadFind(id) != nullptr) {
        panic("test-elf: %s given the ID %u after %u, or found by it before it runs", name, id, lastProgramId);
    }
    lastProgramId = id;
    threadGet(thread);
    // Before it runs, so the thread's exit is the last user's: the boot core, interrupts off, could not call the
    // others.
    addressSpacePut(image->space);
    threadWakeNew(thread);
    int exitCode = waitForExit((struct Program){.thread = thread});
    if (threadFind(id) != nullptr) {
        panic("test-elf: %s still found by its ID %u after its exit", name, id);
    }
    if (exitCode != expected) {
        panic("test-elf: %s failed its check %d (exit status 0x%x)", name, exitCode >> 8, (unsigned)exitCode);
    }
}

static bool coreWanted;

// Takes turns with the program on its core, a slice each, until told to stop.
static void takeTurns(void *) {
    while (__atomic_load_n(&coreWanted, __ATOMIC_RELAXED)) {
        cpuRelax();
    }
}

// The same with the program preempted over and over, which takes a second thread wanting its core.
static void runImagePreempted(const struct ExecImage *image, const char *name, int expected) {
    __atomic_store_n(&coreWanted, true, __ATOMIC_RELAXED);
    struct Thread *rival = threadCreateOn(USER_CORE, takeTurns, nullptr, "test-rival");
    if (rival == nullptr) {
        panic("test-elf: no thread on CPU %u", USER_CORE);
    }
    threadWakeNew(rival);
    runImageTo(image, name, expected);
    __atomic_store_n(&coreWanted, false, __ATOMIC_RELAXED);
}

// A program whose check passing ends it by exit_group(0).
static void runImage(const struct ExecImage *image, const char *name) {
    runImageTo(image, name, 0);
}

// Linux's order below the stack: the static-pie under mmap's base, which is under the stack's top.
static void checkOrder(const struct ExecImage *image) {
    if (!(image->layout.bias < image->space->mmapBase && image->space->mmapBase < image->layout.stackTop &&
          image->layout.stackTop <= USER_SPACE_END)) {
        panic("test-elf: the static-pie at %#llx, mmap's base %#llx, the stack's top %#llx, out of Linux's order",
              (unsigned long long)image->layout.bias, (unsigned long long)image->space->mmapBase,
              (unsigned long long)image->layout.stackTop);
    }
}

void userTestElf(const struct BootInfo *info) {
    struct ExecImage image = loadModule(info, "stack_check");
    runImage(&image, "stack_check");
    logInfo("test-elf: stack_check, a static program, found its registers, stack and memory as Linux starts them");
    struct ExecImage first = loadModule(info, "stack_check_pie");
    struct ExecLayout firstLayout = first.layout;
    uint64_t firstMmapBase = first.space->mmapBase;
    checkOrder(&first);
    runImage(&first, "stack_check_pie");
    logInfo("test-elf: stack_check_pie, a static-pie at %#llx, the same", (unsigned long long)firstLayout.bias);
    struct ExecImage second = loadModule(info, "stack_check_pie");
    checkOrder(&second);
    bool randomize = execKernelContext()->randomize;
    bool same = second.layout.bias == firstLayout.bias && second.layout.stackTop == firstLayout.stackTop &&
                second.space->mmapBase == firstMmapBase;
    bool apart = second.layout.bias != firstLayout.bias && second.layout.stackTop != firstLayout.stackTop &&
                 second.space->mmapBase != firstMmapBase;
    if (randomize ? !apart : !same) {
        panic("test-elf: two loads of stack_check_pie %s", randomize ? "share a place" : "differ under norandmaps");
    }
    runImage(&second, "stack_check_pie");
    if (randomize) {
        logInfo("test-elf: two loads of stack_check_pie: different bases, stacks and mmap bases, each below its stack");
    } else {
        logInfo("test-elf: norandmaps: two loads of stack_check_pie at the same places, the stack's top at %#llx",
                (unsigned long long)second.layout.stackTop);
    }
    // tests/programs/hello.c: its greeting goes to the serial log before this line, which the boot test checks.
    struct ExecImage hello = loadModule(info, "hello");
    runImage(&hello, "hello");
    logInfo("test-elf: hello: write's refusals as Linux's, its greeting, exit_group(0)");
    // tests/programs/startup_check.c: what a libc calls as it starts; its line, through writev, before this one.
    struct ExecImage startup = loadModule(info, "startup_check");
    runImage(&startup, "startup_check");
    logInfo("test-elf: startup_check: writev, getrandom, set_robust_list and IDs answered as Linux's");
    // tests/programs/hello_libc.c linked with others' libcs, unchanged: musl's in external/, glibc's only on a PC that
    // keeps it (docs/architecture/external.md). Each one's printf before its line.
    struct ExecImage musl = loadModule(info, "hello_musl");
    runImage(&musl, "hello_musl");
    logInfo("test-elf: hello_musl: musl's printf, unchanged");
    if (bootModuleFind(info, "hello_glibc") == nullptr) {
        logInfo("test-elf: hello_glibc skipped: not on this PC");
    } else {
        struct ExecImage glibc = loadModule(info, "hello_glibc");
        runImage(&glibc, "hello_glibc");
        logInfo("test-elf: hello_glibc: glibc's printf, unchanged");
    }
    // tests/programs/lazy_memory.c: its line before this one; past the stack's limit, SIGSEGV.
    struct ExecImage lazy = loadModule(info, "lazy_memory");
    runImageTo(&lazy, "lazy_memory", SIGNAL_SEGV);
    logInfo("test-elf: lazy_memory: SIGSEGV past its 8 MiB stack limit");
    // tests/programs/mmap_check.c: its line before this one; then a read of a page it unmapped, SIGSEGV.
    struct ExecImage mapping = loadModule(info, "mmap_check");
    runImageTo(&mapping, "mmap_check", SIGNAL_SEGV);
    logInfo("test-elf: mmap_check: SIGSEGV on a page it unmapped");
    // tests/programs/brk_check.c: its line before this one; then a read of its heap's first page, given back, SIGSEGV.
    struct ExecImage heap = loadModule(info, "brk_check");
    runImageTo(&heap, "brk_check", SIGNAL_SEGV);
    logInfo("test-elf: brk_check: SIGSEGV on a heap page it gave back");
    // tests/programs/mprotect_check.c: its line before this one; then a write to a page it made read-only, SIGSEGV.
    struct ExecImage rights = loadModule(info, "mprotect_check");
    runImageTo(&rights, "mprotect_check", SIGNAL_SEGV);
    logInfo("test-elf: mprotect_check: SIGSEGV on a page it made read-only");
    // tests/programs/madvise_check.c: its line before this one.
    struct ExecImage advice = loadModule(info, "madvise_check");
    runImage(&advice, "madvise_check");
    logInfo("test-elf: madvise_check: madvise answered as Linux's");
    // tests/programs/mremap_check.c: its line before this one; then a read where its block was before a move, SIGSEGV.
    struct ExecImage moves = loadModule(info, "mremap_check");
    runImageTo(&moves, "mremap_check", SIGNAL_SEGV);
    logInfo("test-elf: mremap_check: SIGSEGV where its block was before it moved");
    // tests/programs/mlock_check.c: its line before this one.
    struct ExecImage locks = loadModule(info, "mlock_check");
    runImage(&locks, "mlock_check");
    logInfo("test-elf: mlock_check: mlock answered as Linux's");
    // tests/programs/limits_check.c: its line before this one; then more stack than the limit it lowered, SIGSEGV.
    struct ExecImage limits = loadModule(info, "limits_check");
    runImageTo(&limits, "limits_check", SIGNAL_SEGV);
    logInfo("test-elf: limits_check: SIGSEGV past the stack limit it set");
    // tests/programs/rseq_check.c: its line before this one; then preempted with its rseq area unmapped, SIGSEGV.
    struct ExecImage restartable = loadModule(info, "rseq_check");
    runImagePreempted(&restartable, "rseq_check", SIGNAL_SEGV);
    logInfo("test-elf: rseq_check: SIGSEGV once preempted without its area");
    // tests/programs/arch_prctl_check.c: its line, with what AT_HWCAP2 told it, before this one.
    struct ExecImage segments = loadModule(info, "arch_prctl_check");
    runImage(&segments, "arch_prctl_check");
    logInfo("test-elf: arch_prctl_check: thread-local data reached through FS and GS");
    // tests/programs/clock_check.c: its line before this one.
    struct ExecImage clocks = loadModule(info, "clock_check");
    runImage(&clocks, "clock_check");
    logInfo("test-elf: clock_check: the date and every clock told as Linux's");
    // tests/programs/vdso_check.c: its line before this one, then a write to the clock's page, SIGSEGV. Twice, as the
    // first leaves its copy of the library changed.
    for (unsigned run = 0; run < 2; run++) {
        struct ExecImage vdso = loadModule(info, "vdso_check");
        runImageTo(&vdso, "vdso_check", SIGNAL_SEGV);
    }
    logInfo("test-elf: vdso_check: SIGSEGV on the clock's page, twice; the library never changed");
    // tests/programs/call_cost.c: its line, a system call's cycles, before this one.
    struct ExecImage cost = loadModule(info, "call_cost");
    runImage(&cost, "call_cost");
    logInfo("test-elf: call_cost: a system call timed");
}

// The two programs' flags, the same one twice for two threads of one.
static uint64_t *wishesFlags[2];

// On the programs' core, queued behind both, so neither takes its turns alone.
static void releaseWishes(void *) {
    __atomic_store_n(wishesFlags[0], 1, __ATOMIC_RELEASE);
    __atomic_store_n(wishesFlags[1], 1, __ATOMIC_RELEASE);
}

static struct AddressSpace *wishesSpace(const struct AddressSpaceMemory *memory, uint64_t **flag) {
    unsigned char *page = nullptr;
    struct AddressSpace *space = spaceFor(memory, userProgramWishes, userProgramWishesEnd, &page);
    *flag = (uint64_t *)(page + (userProgramWishesFlag - userProgramWishes));
    return space;
}

// Two threads of the wishes program together on USER_CORE, each wishing or not, in one space or two; the guesses
// dropped there meanwhile.
static uint64_t dropsWhile(const struct AddressSpaceMemory *memory, bool firstWishes, bool secondWishes, bool shared) {
    uint64_t before = schedGuessDrops(USER_CORE);
    struct AddressSpace *space = wishesSpace(memory, &wishesFlags[0]);
    struct AddressSpace *other = space;
    wishesFlags[1] = wishesFlags[0];
    if (shared) {
        addressSpaceGet(other);
    } else {
        other = wishesSpace(memory, &wishesFlags[1]);
    }
    uint64_t value = speculationStandInValue();
    struct Program first = {.thread = startThread(space, USER_STACK + PAGE_SIZE,
                                                  (struct ProgramArguments){.rdi = firstWishes, .rsi = value})};
    struct Program second = {.thread = startThread(other, USER_STACK_SECOND + PAGE_SIZE,
                                                   (struct ProgramArguments){.rdi = secondWishes, .rsi = value})};
    addressSpacePut(space);
    addressSpacePut(other);
    struct Thread *releaser = threadCreateOn(USER_CORE, releaseWishes, nullptr, "test-wishes");
    if (releaser == nullptr) {
        panic("test-wishes: no thread on CPU %u", USER_CORE);
    }
    threadWakeNew(releaser);
    int firstCode = waitForExit(first);
    int secondCode = waitForExit(second);
    if (firstCode != 0 || secondCode != 0) {
        panic("test-wishes: a thread's register was not as it wished (exit codes 0x%x, 0x%x)", (unsigned)firstCode,
              (unsigned)secondCode);
    }
    return schedGuessDrops(USER_CORE) - before;
}

void userTestWishes(const struct AddressSpaceMemory *memory) {
    if (speculationStandInValue() == 0) {
        panic("test-wishes: no stand-in register on this CPU");
    }
    uint64_t neither = dropsWhile(memory, false, false, false);
    uint64_t one = dropsWhile(memory, true, false, false);
    uint64_t siblings = dropsWhile(memory, true, true, true);
    // The last pair's: each one's prctl, and the first's coming after the pair before.
    if (neither != 0 || one < 100 || siblings > 3) {
        panic("test-wishes: guesses dropped %llu times where none asked, %llu where one did, %llu in one program",
              (unsigned long long)neither, (unsigned long long)one, (unsigned long long)siblings);
    }
    logInfo("test-wishes: registers as each thread wished; guesses dropped between programs only where one asked");
    logInfo("test-wishes: dropped %llu times over the turns, %llu in one program's", (unsigned long long)one,
            (unsigned long long)siblings);
}

void userTestPrograms(const struct AddressSpaceMemory *memory) {
    syscallsKept(memory);
    fpuDefaults(memory);
    fpuKept(memory);
    fpuDefaults(memory);
    logInfo("test-user: a new thread starts with FCW 0x37f and MXCSR 0x1f80, before and after others ran");
    segmentsKept(memory);
    preemptedInUserMode(memory);
    nmisInTheEntries(memory);
    ibrsInSystemCalls(memory);
    faultsEndTheThread(memory);
    copiesFromUser(memory);
}
