// The boot's user-mode tests (init/user_tests.h).
#include "init/user_tests.h"

#include "arch/cpu.h"
#include "arch/interrupt_flag.h"
#include "arch/paging.h"
#include "lib/memory.h"
#include "log/log.h"
#include "log/panic.h"
#include "mm/layout.h"
#include "sched/kernel_sched.h"
#include "syscall/kernel_syscall.h"
#include "time/kernel_clock.h"

#include <stdint.h>

// The programs' bytes (init/user_programs.S).
extern const char userProgramSyscalls[];
extern const char userProgramSyscallsEnd[];

// Where a program's code goes, Linux's old static start; its stack the last user page, starting at its top.
static constexpr uint64_t USER_CODE = 0x400000;
static constexpr uint64_t USER_STACK = USER_SPACE_END - PAGE_SIZE;
static constexpr uint64_t USER_WAIT_NS = 1'000'000'000;

// A space holding the program on a page for reading and running, and a stack page; the code written through the
// direct map, as the kernel never writes a user page through its user address (SMAP).
static struct AddressSpace *spaceWithProgram(const struct AddressSpaceMemory *memory, const char *code, size_t size) {
    struct AddressSpace *space = nullptr;
    if (size > PAGE_SIZE || addressSpaceCreate(memory, &space) != 0 ||
        addressSpaceMapZeroed(space, USER_CODE, PAGE_SIZE, 0) != 0 ||
        addressSpaceMapZeroed(space, USER_STACK, PAGE_SIZE, PAGE_WRITE | PAGE_NO_EXECUTE) != 0) {
        panic("test-user: no memory for the program");
    }
    struct PageTranslation translation = {};
    if (pageTableTranslate(memory->tables, space->root, USER_CODE, &translation) != 0) {
        panic("test-user: the program's page is not mapped");
    }
    memcpy(directMapAddress(translation.physical), code, size);
    return space;
}

// Runs the program on CPU 1 until it exits: its exit code. Interrupts stay off in user mode, its flags without IF.
static int runProgram(const struct AddressSpaceMemory *memory, const char *code, const char *end) {
    struct AddressSpace *space = spaceWithProgram(memory, code, (size_t)(end - code));
    struct Thread *thread = userThreadCreateOn(1, space, USER_CODE, USER_STACK + PAGE_SIZE, "test-user");
    if (thread == nullptr) {
        panic("test-user: no thread on CPU 1");
    }
    addressSpacePut(space);
    threadUserFrame(thread)->rflags &= ~CPU_FLAGS_INTERRUPTS;
    threadGet(thread);
    threadWakeNew(thread);
    uint64_t deadline = clockNow() + USER_WAIT_NS;
    while (__atomic_load_n(&thread->state, __ATOMIC_ACQUIRE) != THREAD_DEAD) {
        if (clockNow() > deadline) {
            panic("test-user: the program never exited");
        }
        cpuRelax();
    }
    int exitCode = thread->exitCode;
    threadPut(thread);
    return exitCode;
}

void userTestSyscalls(const struct AddressSpaceMemory *memory) {
    int exitCode = runProgram(memory, userProgramSyscalls, userProgramSyscallsEnd);
    if (exitCode != 0) {
        panic("test-user: the program's check %d failed (exit code 0x%x)", exitCode >> 8, (unsigned)exitCode);
    }
    logInfo("test-user: unknown calls and -1 were -ENOSYS, sched_yield 0, every register kept; exit(0)");
}
