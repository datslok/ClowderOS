// The syscall entry's C half (arch/syscall.h) and Linux's calls by number (syscall/syscall.h): STAR and the mask as
// Linux's syscall_init writes them, do_syscall_64's checks before sysret, array_index_nospec, the dispatch's -ENOSYS
// and its -1 quirk (arch/x86/entry/syscall_64.c), the numbers and names of syscall_64.tbl, write(2) to the console,
// exit(2), exit_group(2) and sched_yield(2).
#include "arch/syscall.h"
#include "fake_core.h"
#include "lib/errno.h"
#include "log/log.h"
#include "log_helpers.h"
#include "proc/process.h"
#include "sched/thread.h"
#include "syscall/handlers.h"
#include "syscall/syscall.h"
#include "syscall/write.h"
#include "test.h"

#include <stddef.h>
#include <string.h>

// The entries (syscall_entry.S, interrupt_stubs.S) are assembled into the tests, their user paths never run; they
// call the kernel's dispatch and work before user mode, which the kernel glue defines. These stand in so the program
// links.
bool syscallDispatch(struct InterruptFrame *frame, int64_t number) {
    (void)frame;
    (void)number;
    return false;
}

void syscallEnterFromUser(void) {}

void syscallExitToUser(struct InterruptFrame *frame) {
    (void)frame;
}

// Linux's MSR_STAR: (__USER32_CS << 16 | __KERNEL_CS) in its high half.
TEST(starHoldsLinuxsSelectors) {
    CHECK_EQUAL(SYSCALL_STAR, 0x0023001000000000ull);
}

// Linux's MSR_SYSCALL_MASK: CF PF AF ZF SF TF IF DF OF IOPL NT RF AC ID.
TEST(theSyscallMaskIsLinuxs) {
    CHECK_EQUAL(SYSCALL_FLAGS_MASK, 0x257fd5ull);
}

// The entry's assembly writes the frame by these offsets (and reads the user's stack 24 past RIP).
TEST(theFrameIsLaidOutAsTheEntryWritesIt) {
    CHECK_EQUAL(sizeof(struct InterruptFrame), 176u);
    CHECK_EQUAL(offsetof(struct InterruptFrame, rax), 80u);
    CHECK_EQUAL(offsetof(struct InterruptFrame, vector), 120u);
    CHECK_EQUAL(offsetof(struct InterruptFrame, errorCode), 128u);
    CHECK_EQUAL(offsetof(struct InterruptFrame, rip), 136u);
    CHECK_EQUAL(offsetof(struct InterruptFrame, rsp) - offsetof(struct InterruptFrame, rip), 24u);
}

// A frame sysret can return through: what the CPU's syscall left, unchanged.
static struct InterruptFrame cleanFrame(void) {
    struct InterruptFrame frame = {
        .rip = 0x401000,
        .rcx = 0x401000,
        .rflags = 0x246,
        .r11 = 0x246,
        .cs = 0x33,
        .ss = 0x2b,
        .rsp = 0x7ffffffde000,
    };
    return frame;
}

TEST(sysretIsUsedForAFrameAsSyscallLeftIt) {
    struct InterruptFrame frame = cleanFrame();
    CHECK(syscallCanSysret(&frame));
    frame.rip = frame.rcx = USER_SPACE_END - 1;
    CHECK(syscallCanSysret(&frame));
}

// Each of Linux's reasons for iret instead.
TEST(iretIsUsedWhenAnyOfLinuxsChecksFails) {
    struct InterruptFrame frame = cleanFrame();
    frame.rcx = 0x401002;
    CHECK(!syscallCanSysret(&frame));
    frame = cleanFrame();
    frame.r11 = 0x247;
    CHECK(!syscallCanSysret(&frame));
    frame = cleanFrame();
    frame.cs = 0x23;
    CHECK(!syscallCanSysret(&frame));
    frame = cleanFrame();
    frame.ss = 0x18;
    CHECK(!syscallCanSysret(&frame));
    frame = cleanFrame();
    frame.rip = frame.rcx = USER_SPACE_END;
    CHECK(!syscallCanSysret(&frame));
    frame = cleanFrame();
    frame.rip = frame.rcx = 0x0000800000000000;
    CHECK(!syscallCanSysret(&frame));
    frame = cleanFrame();
    frame.rflags = frame.r11 = 0x246 | CPU_FLAGS_RESUME;
    CHECK(!syscallCanSysret(&frame));
    frame = cleanFrame();
    frame.rflags = frame.r11 = 0x246 | CPU_FLAGS_TRAP;
    CHECK(!syscallCanSysret(&frame));
}

TEST(anIndexPastTheSizeIsClampedToZero) {
    CHECK_EQUAL(indexNospec(0, 10), 0ull);
    CHECK_EQUAL(indexNospec(9, 10), 9ull);
    CHECK_EQUAL(indexNospec(10, 10), 0ull);
    CHECK_EQUAL(indexNospec(11, 10), 0ull);
    CHECK_EQUAL(indexNospec(UINT64_MAX, 10), 0ull);
}

// Linux's start_thread: user segments, interrupts on, every register zero.
TEST(aNewUserFrameStartsAtItsEntryWithItsStack) {
    struct InterruptFrame frame = syscallUserFrame(0x401000, 0x7ffffffde000);
    CHECK_EQUAL(frame.rip, 0x401000ull);
    CHECK_EQUAL(frame.rsp, 0x7ffffffde000ull);
    CHECK_EQUAL(frame.cs, 0x33ull);
    CHECK_EQUAL(frame.ss, 0x2bull);
    CHECK_EQUAL(frame.rflags, 0x202ull);
    CHECK_EQUAL(frame.vector, UINT64_MAX);
    CHECK_EQUAL(frame.rax | frame.rdi | frame.rbx | frame.rbp | frame.r15 | frame.errorCode, 0ull);
}

// A table of the tests' own, its handler noting the arguments it read.
static uint64_t argumentsSeen[6];

static int64_t noteArguments(struct InterruptFrame *frame) {
    for (unsigned index = 0; index < 6; index++) {
        argumentsSeen[index] = syscallArgument(frame, index);
    }
    return 42;
}

static SyscallHandler *const testHandlers[SYSCALL_COUNT] = {[5] = noteArguments, [SYSCALL_COUNT - 1] = noteArguments};

// Linux's x86-64 order: rdi, rsi, rdx, r10, r8, r9, never rcx.
TEST(aCallRunsItsHandlerWithLinuxsArgumentsAndItsResultGoesToRax) {
    struct InterruptFrame frame = {.rdi = 1, .rsi = 2, .rdx = 3, .rcx = 99, .r10 = 4, .r8 = 5, .r9 = 6};
    CHECK(syscallRun(testHandlers, &frame, 5));
    CHECK_EQUAL(frame.rax, 42ull);
    for (unsigned index = 0; index < 6; index++) {
        CHECK_EQUAL(argumentsSeen[index], index + 1ull);
    }
}

// The table's last number is in it.
TEST(theLastNumberRunsItsHandler) {
    struct InterruptFrame frame = {};
    CHECK(syscallRun(testHandlers, &frame, SYSCALL_COUNT - 1));
    CHECK_EQUAL(frame.rax, 42ull);
}

// A number Linux has, or a hole in its table, with no handler here: Linux's sys_ni_syscall.
TEST(aCallWithNoHandlerIsEnosys) {
    struct InterruptFrame frame = {.rax = 7};
    CHECK(!syscallRun(testHandlers, &frame, 4));
    CHECK_EQUAL((int64_t)frame.rax, -ENOSYS);
    frame.rax = 7;
    CHECK(!syscallRun(testHandlers, &frame, 400));
    CHECK_EQUAL((int64_t)frame.rax, -ENOSYS);
}

// Past the table, a negative number read as unsigned too: -ENOSYS; -1 alone leaves rax as the entry set it.
TEST(aNumberPastTheTableIsEnosysButMinusOneLeavesRax) {
    const int64_t numbers[] = {SYSCALL_COUNT, 100'000, (int64_t)1 << 40, -2, INT64_MIN};
    for (size_t index = 0; index < sizeof(numbers) / sizeof(numbers[0]); index++) {
        struct InterruptFrame frame = {.rax = 7};
        CHECK(!syscallRun(testHandlers, &frame, numbers[index]));
        CHECK_EQUAL((int64_t)frame.rax, -ENOSYS);
    }
    struct InterruptFrame frame = {.rax = (uint64_t)-ENOSYS};
    CHECK(!syscallRun(testHandlers, &frame, -1));
    CHECK_EQUAL((int64_t)frame.rax, -ENOSYS);
    frame.rax = 1234;
    CHECK(!syscallRun(testHandlers, &frame, -1));
    CHECK_EQUAL(frame.rax, 1234ull);
}

// Linux's syscall_64.tbl at v7.4-rc5: 473 numbers, the hole between uprobe (336) and pidfd_send_signal (424)
// unnamed.
TEST(theNumbersAndNamesAreLinuxs) {
    CHECK_EQUAL(SYSCALL_COUNT, 473u);
    CHECK_EQUAL(SYS_read, 0u);
    CHECK_EQUAL(SYS_write, 1u);
    CHECK_EQUAL(SYS_mmap, 9u);
    CHECK_EQUAL(SYS_brk, 12u);
    CHECK_EQUAL(SYS_sched_yield, 24u);
    CHECK_EQUAL(SYS_exit, 60u);
    CHECK_EQUAL(SYS_arch_prctl, 158u);
    CHECK_EQUAL(SYS_exit_group, 231u);
    CHECK_EQUAL(syscallName(0), "read");
    CHECK_EQUAL(syscallName(60), "exit");
    CHECK_EQUAL(syscallName(334), "rseq");
    CHECK_EQUAL(syscallName(335), "uretprobe");
    CHECK_EQUAL(syscallName(336), "uprobe");
    CHECK_EQUAL(syscallName(337), (const char *)nullptr);
    CHECK_EQUAL(syscallName(423), (const char *)nullptr);
    CHECK_EQUAL(syscallName(424), "pidfd_send_signal");
    CHECK_EQUAL(syscallName(472), "fchroot");
    CHECK_EQUAL(syscallName(473), (const char *)nullptr);
    CHECK_EQUAL(syscallName(-1), (const char *)nullptr);
}

TEST(theKernelAnswersItsCalls) {
    CHECK_EQUAL(syscallHandlers[SYS_write], sysWrite);
    CHECK_EQUAL(syscallHandlers[SYS_mmap], sysMmap);
    CHECK_EQUAL(syscallHandlers[SYS_mprotect], sysMprotect);
    CHECK_EQUAL(syscallHandlers[SYS_munmap], sysMunmap);
    CHECK_EQUAL(syscallHandlers[SYS_mremap], sysMremap);
    CHECK_EQUAL(syscallHandlers[SYS_madvise], sysMadvise);
    CHECK_EQUAL(syscallHandlers[SYS_exit], sysExit);
    CHECK_EQUAL(syscallHandlers[SYS_exit_group], sysExitGroup);
    CHECK_EQUAL(syscallHandlers[SYS_sched_yield], sysSchedYield);
    CHECK_EQUAL(syscallHandlers[SYS_read], (SyscallHandler *)nullptr);
}

// What write(2) sends the kernel's log, and in how many pieces.
static struct Collected written;
static unsigned writes;
static size_t pieceLengths[4];

static void countWrite(void *context, const char *text, size_t length) {
    if (writes < sizeof(pieceLengths) / sizeof(pieceLengths[0])) {
        pieceLengths[writes] = length;
    }
    writes++;
    collectWrite(context, text, length);
}

static struct LogConsole writtenConsole;

static int64_t callWrite(uint64_t fd, const void *buffer, uint64_t count) {
    collectFromNow(&kernelLog, &writtenConsole, &written);
    writtenConsole.write = countWrite;
    writes = 0;
    struct InterruptFrame frame = {.rdi = fd, .rsi = (uint64_t)(uintptr_t)buffer, .rdx = count};
    int64_t result = sysWrite(&frame);
    logRemoveConsole(&kernelLog, &writtenConsole);
    return result;
}

// Linux's MAX_RW_COUNT, INT_MAX rounded down to a page; its tty's chunk.
TEST(writesLimitsAreLinuxs) {
    CHECK_EQUAL(WRITE_COUNT_MAX, 0x7ffff000ull);
    CHECK_EQUAL(TTY_WRITE_CHUNK, (size_t)2048);
}

// Until files exist, fds 0, 1 and 2 are the console, as Linux's console_on_rootfs opens /dev/console read-write for
// init and dups it twice; the fd is Linux's unsigned int, its high half ignored.
TEST(writeSendsFdsZeroToTwoToTheConsole) {
    CHECK_EQUAL(callWrite(1, "Hello, world!\n", 14), 14);
    CHECK_EQUAL(written.text, "Hello, world!\n");
    CHECK_EQUAL(callWrite(2, "err", 3), 3);
    CHECK_EQUAL(written.text, "err");
    CHECK_EQUAL(callWrite(0, "in", 2), 2);
    CHECK_EQUAL(written.text, "in");
    CHECK_EQUAL(callWrite(0x100000001, "high", 4), 4);
    CHECK_EQUAL(written.text, "high");
}

// Linux's ksys_write and vfs_write: a closed fd first, -EBADF whatever the buffer; then -EFAULT for a range not all
// in user space; nothing written either way.
TEST(writeRefusesInLinuxsOrder) {
    CHECK_EQUAL(callWrite(3, "x", 1), (int64_t)-EBADF);
    CHECK_EQUAL(callWrite(0xffffffff, "x", 1), (int64_t)-EBADF);
    CHECK_EQUAL(callWrite(3, (const void *)0xffff800000000000, 1), (int64_t)-EBADF);
    CHECK_EQUAL(callWrite(1, (const void *)0xffff800000000000, 1), (int64_t)-EFAULT);
    CHECK_EQUAL(callWrite(1, "x", UINT64_MAX), (int64_t)-EFAULT);
    CHECK_EQUAL(writes, 0u);
}

// No bytes: 0, the buffer never read, even a null one.
TEST(writingNothingIsZero) {
    CHECK_EQUAL(callWrite(1, nullptr, 0), 0);
    CHECK_EQUAL(writes, 0u);
}

// Linux's iterate_tty_write: copied in and sent 2048 bytes at a time.
TEST(aLongWriteGoesInTtyChunks) {
    static char text[5000];
    for (size_t index = 0; index < sizeof(text); index++) {
        text[index] = (char)('a' + index % 26);
    }
    CHECK_EQUAL(callWrite(1, text, sizeof(text)), (int64_t)sizeof(text));
    CHECK_EQUAL(writes, 3u);
    CHECK_EQUAL(pieceLengths[0], (size_t)2048);
    CHECK_EQUAL(pieceLengths[1], (size_t)2048);
    CHECK_EQUAL(pieceLengths[2], (size_t)904);
    CHECK_EQUAL(written.length, sizeof(text));
    CHECK(memcmp(written.text, text, sizeof(text)) == 0);
}

static struct FakeCore core;

static void callExit(void *argument) {
    sysExit(argument);
}

static void callExitGroup(void *argument) {
    sysExitGroup(argument);
}

static void checkExitCode(void (*call)(void *), const char *name) {
    fakeCoreStart(&core, 2'100'000, 1'000'000'000);
    struct InterruptFrame frame = {.rdi = 0x1234};
    struct Thread *thread = threadMake(&core.queue, call, &frame, name);
    REQUIRE(thread != nullptr);
    struct Process process = {};
    processStart(&process, thread);
    threadGet(thread);
    runQueueAdd(&core.queue, thread);
    for (unsigned turn = 0; turn < 10 && !runQueueOnlyIdle(&core.queue); turn++) {
        threadYield();
    }
    CHECK_EQUAL(__atomic_load_n(&thread->state, __ATOMIC_RELAXED), THREAD_DEAD);
    CHECK_EQUAL(thread->exitCode, 0x3400);
    threadPut(thread);
}

// exit(2): the status's low 8 bits in bits 8-15 of the exit code, as wait4 reports them; the thread ends.
TEST(exitEndsTheThreadWithLinuxsExitCode) {
    checkExitCode(callExit, "exit");
}

// exit_group(2): the same code, as Linux's do_group_exit passes do_exit.
TEST(exitGroupEndsTheThreadWithLinuxsExitCode) {
    checkExitCode(callExitGroup, "exit_group");
}

TEST(schedYieldIsZero) {
    fakeCoreStart(&core, 2'100'000, 1'000'000'000);
    struct InterruptFrame frame = {};
    CHECK_EQUAL(sysSchedYield(&frame), 0);
}

// Linux's task_pt_regs: a thread's user frame at its stack's top, its kernel stack starting below.
TEST(aThreadsUserFrameIsAtItsStacksTopAndItsKernelStackBelow) {
    fakeCoreStart(&core, 2'100'000, 1'000'000'000);
    struct Thread *thread = threadMake(&core.queue, callExit, nullptr, "frame");
    REQUIRE(thread != nullptr);
    uintptr_t top = (uintptr_t)thread->stack + KERNEL_STACK_SIZE;
    CHECK_EQUAL((uintptr_t)threadUserFrame(thread), top - sizeof(struct InterruptFrame));
    CHECK(thread->stackPointer < (uintptr_t)threadUserFrame(thread));
    struct InterruptFrame exitFrame = {};
    thread->argument = &exitFrame;
    struct Process process = {};
    processStart(&process, thread);
    runQueueAdd(&core.queue, thread);
    for (unsigned turn = 0; turn < 10 && !runQueueOnlyIdle(&core.queue); turn++) {
        threadYield();
    }
}
