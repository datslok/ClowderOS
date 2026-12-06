// The boot's user-mode tests (init/user_tests.h).
#include "init/user_tests.h"

#include "arch/cpu.h"
#include "arch/paging.h"
#include "lib/memory.h"
#include "log/log.h"
#include "log/panic.h"
#include "mm/layout.h"
#include "sched/kernel_sched.h"
#include "smp/kernel_backtrace.h"
#include "syscall/kernel_syscall.h"
#include "time/kernel_clock.h"

#include <stdint.h>

// The programs' bytes (init/user_programs.S).
extern const char userProgramSyscalls[];
extern const char userProgramSyscallsEnd[];
extern const char userProgramSpin[];
extern const char userProgramSpinFlag[];
extern const char userProgramSpinEnd[];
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

// Where a program's code goes, Linux's old static start; its stack the last user page, starting at its top.
static constexpr uint64_t USER_CODE = 0x400000;
static constexpr uint64_t USER_STACK = USER_SPACE_END - PAGE_SIZE;
static constexpr uint64_t USER_WAIT_NS = 1'000'000'000;
// The core the programs run on: not the boot core, which waits for them.
static constexpr unsigned USER_CORE = 1;

// A program started on USER_CORE: its thread, held, and its code page's bytes as the kernel reaches them.
struct Program {
    struct Thread *thread;
    unsigned char *code;
};

// A space holding the program on a page for reading and running, and a stack page; the code written through the
// direct map, as the kernel never writes a user page through its user address (SMAP). The thread runs in it, argument
// in RDI, every other register zero.
static struct Program startProgram(const struct AddressSpaceMemory *memory, const char *code, const char *end,
                                   uint64_t argument) {
    size_t size = (size_t)(end - code);
    struct AddressSpace *space = nullptr;
    if (size > PAGE_SIZE || addressSpaceCreate(memory, &space) != 0 ||
        addressSpaceMapZeroed(space, USER_CODE, PAGE_SIZE, 0) != 0 ||
        addressSpaceMapZeroed(space, USER_STACK, PAGE_SIZE, PAGE_WRITE | PAGE_NO_EXECUTE) != 0) {
        panic("test-user: no memory for a program");
    }
    struct PageTranslation translation = {};
    if (pageTableTranslate(memory->tables, space->root, USER_CODE, &translation) != 0) {
        panic("test-user: the program's page is not mapped");
    }
    unsigned char *page = directMapAddress(translation.physical);
    memcpy(page, code, size);
    struct Thread *thread = userThreadCreateOn(USER_CORE, space, USER_CODE, USER_STACK + PAGE_SIZE, "test-user");
    if (thread == nullptr) {
        panic("test-user: no thread on CPU %u", USER_CORE);
    }
    addressSpacePut(space);
    threadUserFrame(thread)->rdi = argument;
    threadGet(thread);
    threadWakeNew(thread);
    return (struct Program){.thread = thread, .code = page};
}

// Its exit code, once it ended; the thread let go.
static int waitForExit(struct Program program) {
    uint64_t deadline = clockNow() + USER_WAIT_NS;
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
    return waitForExit(startProgram(memory, code, end, argument));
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

static unsigned char *spinFlag;
static bool releaserRan;

// On the spinner's core: it can only run if the spinner was preempted in user mode.
static void releaseSpinner(void *) {
    __atomic_store_n(&releaserRan, true, __ATOMIC_RELAXED);
    __atomic_store_n((uint64_t *)spinFlag, 1, __ATOMIC_RELEASE);
}

// The spinner never enters the kernel: the slice's timer, an interrupt from user mode, hands its core to the
// releaser; NMIs reach it in user mode meanwhile.
static void preemptedInUserMode(const struct AddressSpaceMemory *memory) {
    struct Program spinner = startProgram(memory, userProgramSpin, userProgramSpinEnd, 0);
    spinFlag = spinner.code + (userProgramSpinFlag - userProgramSpin);
    // Long enough to be in its loop, so the backtrace's NMI finds it in user mode.
    uint64_t settle = clockNow() + 10'000'000;
    while (clockNow() < settle) {
        cpuRelax();
    }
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

void userTestPrograms(const struct AddressSpaceMemory *memory) {
    syscallsKept(memory);
    preemptedInUserMode(memory);
    faultsEndTheThread(memory);
}
