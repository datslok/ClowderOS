// The kernel's entry, called by the boot loader: it brings each system up in order (docs/architecture/build.md), then
// halts until there is more to run.
// The boot's prefix before any header, as several bring in log/log.h, which sets the default.
#define LOG_PREFIX "boot: "

#include <stdint.h>

#include "acpi/acpi.h"
#include "acpi/fadt.h"
#include "arch/cpu.h"
#include "arch/fpu.h"
#include "arch/gdt.h"
#include "arch/idle.h"
#include "arch/idt.h"
#include "arch/interrupt_flag.h"
#include "arch/page.h"
#include "arch/per_core.h"
#include "arch/qemu.h"
#include "arch/safe_return.h"
#include "arch/sections.h"
#include "arch/syscall.h"
#include "boot/boot.h"
#include "init/commands.h"
#include "init/isolation.h"
#include "init/memory.h"
#include "init/patch.h"
#include "init/safe_return_test.h"
#include "init/speculation.h"
#include "init/test_wait.h"
#include "init/thread_tests.h"
#include "init/user_tests.h"
#include "init/version.h"
#include "irq/apic.h"
#include "irq/exceptions.h"
#include "irq/lines.h"
#include "irq/nmi.h"
#include "irq/pic8259.h"
#include "irq/vectors.h"
#include "irq/work.h"
#include "lib/memory.h"
#include "log/console.h"
#include "log/log.h"
#include "log/panic.h"
#include "log/picture.h"
#include "log/serial.h"
#include "mce/kernel_mce.h"
#include "mce/mce.h"
#include "mm/address_space.h"
#include "mm/kernel_mtrr.h"
#include "mm/layout.h"
#include "mm/memory_stress.h"
#include "mm/mtrr.h"
#include "mm/pti.h"
#include "proc/kernel_exec.h"
#include "proc/limits.h"
#include "random/kernel_random.h"
#include "sched/kernel_sched.h"
#include "settings/settings.h"
#include "smp/cores.h"
#include "smp/kernel_backtrace.h"
#include "smp/kernel_call.h"
#include "smp/kernel_stop.h"
#include "smp/kernel_trampoline.h"
#include "smp/wake.h"
#include "speculation/speculation.h"
#include "syscall/kernel_syscall.h"
#include "time/clock_page.h"
#include "time/kernel_clock.h"
#include "time/kernel_hpet.h"
#include "time/kernel_real_time.h"
#include "time/kernel_timer.h"

// The boot tests' switches (the Makefile's BOOT_TESTS), as settings. test-exit ends QEMU with a code the runner reads
// (arch/qemu.h); only then, as on a real PC the port may be another device's. test-panic panics on purpose;
// test-panic-in-panic adds a console that panics while the panic prints on it; test-double-free frees a page from the
// buddy twice, which must panic, and test-double-kfree a block from kmalloc; test-corrupt-link writes from a kmalloc
// block over its slab's page, which the slab must catch; test-bad-vfree frees a vmalloc buffer twice. test-screen logs
// a line at three levels and waits, not exiting, so the runner can take the screen's picture. test-stress runs the
// allocators' stress test on real pages (mm/memory_stress.h), panicking on what it finds. test-invalid-opcode runs
// ud2, which the interrupt table must catch; test-null-read reads address 0, never mapped, a page fault;
// test-stack-overflow recurses into the boot stack's guard page, a #DF the IST's stack must catch; test-idt-write
// writes to the interrupt table where sidt says it is, which must fault once it is read-only. test-fault= names one of
// Linux's lkdtm cases (runFaultTest).
static bool testExit;
static bool testInvalidOpcode;
static bool testNullRead;
static bool testStackOverflow;
static bool testIdtWrite;
static bool testPanic;
static bool testPanicInPanic;
static bool testDoubleFree;
static bool testDoubleKfree;
static bool testCorruptLink;
static bool testBadVfree;
static bool testScreen;
static bool testStress;

// test-nmi-wait: once the timers run, the boot waits for an NMI (the runner's QEMU sends one when it sees the waiting
// line) and goes on. test-nested-nmi: an NMI sent to this core sends a second and runs an IRET, which lets the second
// in at once, nested; Linux's entry makes it run after the first, never inside it.
static bool testNmiWait;
static bool testNestedNmi;

// test-mce-wait: once the poll runs, the boot waits for an error the machine-check banks log (the runner's QEMU
// injects one when it sees the waiting line) and goes on.
static bool testMceWait;
// test-mce-twice: the boot waits for a machine-check exception, then for a second: one while MCIP is still set would
// shut the core down, so surviving both shows the handler cleared it (the runner's QEMU injects each when it sees the
// line waiting for it).
static bool testMceTwice;

// test-idle: the boot ends idle, halted with interrupts on, and exits once a timer event 1.5 s on wakes it: past the
// clock's refinement at 1 s, so the boot test sees it and the core woken from halt by the timer. A wake-up more than
// 100 ms late is tried again, for TEST_WAIT_NS: a busy host delays some, a timer at a wrong rate every one.
static bool testIdle;
static constexpr uint64_t TEST_IDLE_NS = 1'500'000'000;
static constexpr uint64_t TEST_IDLE_LATE_NS = 100'000'000;

// test-tsc-sync: Linux's TSC warp test run on each core although tsc=reliable says to trust the TSC: QEMU's software
// CPU is never invariant, so its boots always run reliable, and the test would never run there.
static bool testTscSync;

// test-mtrr-check: each core copies the boot core's MTRRs a second time, which must find nothing left to change.
static bool testMtrrCheck;

// test-stop: once every core runs, the boot core stops the others as a panic does and says how many are left online.
// test-stop-deaf: CPU 1 first spins forever in a timer event, interrupts off, deaf to the stop vector, so only an NMI
// stops it; with test-panic, the panic's stop takes the NMI.
static bool testStop;
static bool testStopDeaf;

// test-backtrace: once every core runs, the boot core asks every core for its NMI backtrace, as Linux's sysrq 'l'.
static bool testBacktrace;

// test-threads, test-thread-panic, test-thread-overflow, test-preempt, test-spaces, test-wake, test-balance:
// init/thread_tests.h.
static bool testThreads;
static bool testThreadPanic;
static bool testThreadOverflow;
static bool testPreempt;
static bool testSpaces;
// test-user, test-elf: init/user_tests.h.
static bool testUser;
static bool testEntryDebug;
static struct SpeculationTests testSpeculation;
// test-safe-return: init/safe_return_test.h.
static bool testSafeReturn;
static bool testElf;
static uint64_t testElfSkipped;
static bool testWake;
static bool testBalance;
static bool testWakeStress;

// Linux's lkdtm cases (drivers/misc/lkdtm/perms.c) by its names, as its lkdtm.cpoint_type= takes them; "none" first.
// Each must end in a page fault. The boot stack lies in the image's data, so EXEC_STACK covers lkdtm's EXEC_DATA; the
// data read-only after init is boot-idt-write-test's.
enum FaultTest {
    FAULT_NONE,
    FAULT_WRITE_KERN,
    FAULT_WRITE_RO,
    FAULT_EXEC_RODATA,
    FAULT_EXEC_STACK,
    FAULT_EXEC_KMALLOC,
    FAULT_EXEC_VMALLOC,
    FAULT_WRITE_PER_CORE,
    FAULT_WRITE_DIRECT_MAP
};
static const char *const FAULT_TESTS[] = {"none",         "WRITE_KERN",     "WRITE_RO",
                                          "EXEC_RODATA",  "EXEC_STACK",     "EXEC_KMALLOC",
                                          "EXEC_VMALLOC", "WRITE_PER_CORE", "WRITE_DIRECT_MAP"};
static int testFault;
static const struct Setting TEST_SETTINGS[] = {
    {.name = "test-exit", .type = SETTING_BOOL, .variable = &testExit},
    {.name = "test-panic", .type = SETTING_BOOL, .variable = &testPanic},
    {.name = "test-panic-in-panic", .type = SETTING_BOOL, .variable = &testPanicInPanic},
    {.name = "test-double-free", .type = SETTING_BOOL, .variable = &testDoubleFree},
    {.name = "test-double-kfree", .type = SETTING_BOOL, .variable = &testDoubleKfree},
    {.name = "test-corrupt-link", .type = SETTING_BOOL, .variable = &testCorruptLink},
    {.name = "test-bad-vfree", .type = SETTING_BOOL, .variable = &testBadVfree},
    {.name = "test-screen", .type = SETTING_BOOL, .variable = &testScreen},
    {.name = "test-idle", .type = SETTING_BOOL, .variable = &testIdle},
    {.name = "test-tsc-sync", .type = SETTING_BOOL, .variable = &testTscSync},
    {.name = "test-mtrr-check", .type = SETTING_BOOL, .variable = &testMtrrCheck},
    {.name = "test-stop", .type = SETTING_BOOL, .variable = &testStop},
    {.name = "test-stop-deaf", .type = SETTING_BOOL, .variable = &testStopDeaf},
    {.name = "test-backtrace", .type = SETTING_BOOL, .variable = &testBacktrace},
    {.name = "test-threads", .type = SETTING_BOOL, .variable = &testThreads},
    {.name = "test-thread-panic", .type = SETTING_BOOL, .variable = &testThreadPanic},
    {.name = "test-thread-overflow", .type = SETTING_BOOL, .variable = &testThreadOverflow},
    {.name = "test-preempt", .type = SETTING_BOOL, .variable = &testPreempt},
    {.name = "test-spaces", .type = SETTING_BOOL, .variable = &testSpaces},
    {.name = "test-user", .type = SETTING_BOOL, .variable = &testUser},
    {.name = "test-ibrs", .type = SETTING_BOOL, .variable = &testSpeculation.ibrs},
    {.name = "test-wishes", .type = SETTING_BOOL, .variable = &testSpeculation.wishes},
    {.name = "test-safe-return", .type = SETTING_BOOL, .variable = &testSafeReturn},
    {.name = "test-entry-debug", .type = SETTING_BOOL, .variable = &testEntryDebug},
    {.name = "test-elf", .type = SETTING_BOOL, .variable = &testElf},
    {.name = "test-elf-skip", .type = SETTING_HANDLER, .variable = &testElfSkipped, .handler = userTestElfSkip},
    {.name = "test-wake", .type = SETTING_BOOL, .variable = &testWake},
    {.name = "test-balance", .type = SETTING_BOOL, .variable = &testBalance},
    {.name = "test-wake-stress", .type = SETTING_BOOL, .variable = &testWakeStress},
    {.name = "test-stress", .type = SETTING_BOOL, .variable = &testStress},
    {.name = "test-invalid-opcode", .type = SETTING_BOOL, .variable = &testInvalidOpcode},
    {.name = "test-null-read", .type = SETTING_BOOL, .variable = &testNullRead},
    {.name = "test-stack-overflow", .type = SETTING_BOOL, .variable = &testStackOverflow},
    {.name = "test-idt-write", .type = SETTING_BOOL, .variable = &testIdtWrite},
    {.name = "test-nmi-wait", .type = SETTING_BOOL, .variable = &testNmiWait},
    {.name = "test-nested-nmi", .type = SETTING_BOOL, .variable = &testNestedNmi},
    {.name = "test-mce-wait", .type = SETTING_BOOL, .variable = &testMceWait},
    {.name = "test-mce-twice", .type = SETTING_BOOL, .variable = &testMceTwice},
    {.name = "test-fault",
     .type = SETTING_CHOICE,
     .variable = &testFault,
     .choices = FAULT_TESTS,
     .choiceCount = sizeof(FAULT_TESTS) / sizeof(FAULT_TESTS[0])},
};

static constexpr uint64_t BYTES_PER_MIB = 1024 * 1024;

// The panic's settings, kept for the second half of the boot; the tests read its QEMU switch.
static struct PanicSetup panicSettings;

// A boot test's pass, every line out first: another core may still be printing lines this one left it.
static void qemuPass(void) {
    logSync(&kernelLog);
    qemuExit(QEMU_EXIT_PASSED);
}

// Static, not on the stack: about 94 KB, mostly the symbols' room, and Limine's stack is only promised 64 KB.
static struct BootInfo bootInfo;
static struct SerialPort com1;
static struct LogConsole serialConsole = {.write = serialConsoleWrite, .context = &com1};

// The screen's grids: static, as there is no allocator until phase 2 (about 4 MiB of .bss, zeroed by Limine).
static struct Console screen;
static struct ConsoleCell screenCells[CONSOLE_KERNEL_CELLS];
static struct ConsoleCell screenShown[CONSOLE_KERNEL_CELLS];
static struct LogConsole screenConsole = {
    .write = consoleLogWrite,
    .level = consoleLogLevel,
    .flush = consoleLogFlush,
    .context = &screen,
};
// What a panic draws once the screen console runs: the cat pushing the kernel off a table, the reason, the log.
static const struct PanicScreen panicScreen = {
    .console = &screen,
    .logConsole = &screenConsole,
    .picture = &panicCat,
};

// The kernel's page tables and boot stack (init/memory.h).
static struct KernelMemory kernelMemory;

// The words no setting took, init's once there is one (phase 5). Static: about 2 KB.
static struct SettingsUnknown unknownWords;

// Problems with the command line, in Linux's words and at its levels (pr_err, pr_notice), without the boot prefix.
static void reportSettingError(void *context, const char *format, va_list arguments) {
    (void)context;
    logWriteListTo(&kernelLog, LOG_ERR, format, arguments);
}

static void reportSettingNotice(void *context, const char *format, va_list arguments) {
    (void)context;
    logWriteListTo(&kernelLog, LOG_NOTICE, format, arguments);
}

static const struct SettingsReport settingsReport = {.error = reportSettingError, .notice = reportSettingNotice};

// Every system's settings, filled by applySettings, kept for the serial command `settings`.
static struct SettingsTable allSettings[22];
static size_t allSettingsCount;

// Every system's settings, each table named once (docs/architecture/settings.md). Before the screen console starts,
// so its font and the log's level apply to it. 0, or -E2BIG past init's limits, a panic once the screen shows it.
static int applySettings(const struct BootInfo *info) {
    if (info->commandLineCut) {
        logWarning("command line cut at %zu bytes, Linux's limit", COMMAND_LINE_SIZE - 1);
    }
    const struct SettingsTable tables[] = {
        logSettings,          panicInfoSettings,
        fontSettings,         buddySettings,
        addressSpaceSettings, layoutSettings,
        ptiSettings,          acpiSettings,
        apicSettings,         clockSettings,
        hpetSettings,         nmiSettings,
        mceSettings,          smpSettings,
        smpBacktraceSettings, mtrrSettings,
        schedSettings,        commandSettings,
        execSettings,         tlbSettings,
        speculationSettings,  SETTINGS_TABLE(TEST_SETTINGS),
    };
    static_assert(sizeof(tables) == sizeof(allSettings));
    allSettingsCount = sizeof(tables) / sizeof(tables[0]);
    memcpy(allSettings, tables, sizeof(tables));
    if (settingsCheckTables(allSettings, allSettingsCount) != 0) {
        panic("a setting's name is declared twice");
    }
    return settingsApply(info->commandLine, allSettings, allSettingsCount, &settingsReport, &unknownWords);
}

// Linux's panic past init's limits (init/main.c, start_kernel), naming the word as written, "name=value" for the
// environment.
[[noreturn]] static void panicTooManyWords(const struct SettingsUnknown *unknown) {
    const struct CommandLineWord *word = &unknown->tooMany;
    if (word->value == nullptr) {
        panic("Too many boot %s vars at `%.*s'", unknown->tooManyKind, (int)word->nameLength, word->name);
    }
    panic("Too many boot %s vars at `%.*s=%.*s'", unknown->tooManyKind, (int)word->nameLength, word->name,
          (int)word->valueLength, word->value);
}

// Lines logged before this wait in the log's ring and are sent when the console is added.
static bool startSerialConsole(void) {
    int error = serialStart(&com1, SERIAL_COM1, SERIAL_BAUD_DEFAULT);
    if (error != 0) {
        logWarning("no serial console on COM1 (error %d)", error);
        return false;
    }
    logAddConsole(&kernelLog, &serialConsole);
    logInfo("serial console on COM1 at %u baud", (unsigned)SERIAL_BAUD_DEFAULT);
    return true;
}

static void logHandOver(const struct BootInfo *info) {
    uint64_t usable = 0;
    for (size_t index = 0; index < info->memoryRegionCount; index++) {
        if (info->memoryRegions[index].type == BOOT_MEMORY_USABLE) {
            usable += info->memoryRegions[index].length;
        }
    }
    logInfo("memory map: %zu regions, %llu MiB usable", info->memoryRegionCount,
            (unsigned long long)(usable / BYTES_PER_MIB));
    if (info->hasFramebuffer) {
        logInfo("screen: %llux%llu, %u bits a pixel", (unsigned long long)info->framebuffer.width,
                (unsigned long long)info->framebuffer.height, (unsigned)info->framebuffer.bitsPerPixel);
    } else {
        logWarning("no screen: %s", info->screenRefusal);
    }
    logInfo("command line: %s", info->commandLine);
    if (info->symbolsRefusal != nullptr) {
        logWarning("no names in call stacks: %s", info->symbolsRefusal);
    } else {
        logInfo("symbols: %zu", info->symbols.count);
    }
    if (info->symbols.dropped != 0) {
        logWarning("symbols: %zu past the room, not named", info->symbols.dropped);
    }
}

// The font console.font= chose, else by the upright screen's size (8x16, or 16x32 on big screens); the boot's lines so
// far replay from the log's ring when the screen is added, as on the serial port.
static bool startScreenConsole(const struct BootInfo *info) {
    if (!info->hasFramebuffer) {
        return false;
    }
    struct Screen upright;
    screenInit(&upright, &info->framebuffer);
    const struct Font *font = fontForScreen(upright.width, upright.height);
    int error = consoleInit(&screen, &info->framebuffer, font, screenCells, screenShown, CONSOLE_KERNEL_CELLS);
    if (error != 0) {
        logWarning("no screen console (error %d)", error);
        return false;
    }
    logAddConsole(&kernelLog, &screenConsole);
    logInfo("screen console: %ux%u cells of %ux%u", (unsigned)screen.columns, (unsigned)screen.rows,
            (unsigned)screen.font->width, (unsigned)screen.font->height);
    return true;
}

// The last line is the one the runner waits for: the lines before it are drawn by then, as the screen draws each
// line before the kernel goes on.
static void runScreenTest(void) {
    if (!testScreen) {
        return;
    }
    logError("test-screen: an error, in red");
    logWarning("test-screen: a warning, in yellow");
    logInfo("test-screen: information, in grey");
    // Norwegian's letters and box drawing, in UTF-8: the screen test reads them back in both fonts.
    logInfo("test-screen: æøå ÆØÅ ╔═╗│┼░▓");
    logInfo("test-screen: drawn");
    cpuHaltForever();
}

static bool startsWith(const char *text, size_t length, const char *start) {
    size_t index = 0;
    while (start[index] != '\0' && index < length && text[index] == start[index]) {
        index++;
    }
    return start[index] == '\0';
}

// test-panic-in-panic's console: it panics on any panic line it is asked to print, so the nested panic runs.
static void panickingConsoleWrite(void *context, const char *text, size_t length) {
    (void)context;
    if (startsWith(text, length, "Kernel panic")) {
        panic("a console panicked");
    }
}

static struct LogConsole panickingConsole = {.write = panickingConsoleWrite};

// A wild write from a 64 B block over its whole page, the slab's: the one slot left on its free list, wherever the
// shuffle put it, has its link overwritten, read when the magazine runs dry and refills from the slab.
static void runCorruptLinkTest(void) {
    if (!testCorruptLink) {
        return;
    }
    unsigned char *block = kmalloc(64, GFP_KERNEL);
    if (block == nullptr) {
        return;
    }
    memset((void *)((uintptr_t)block & ~(PAGE_SIZE - 1)), 0x41, PAGE_SIZE);
    for (unsigned count = 0; count < 2 * SLAB_LARGEST_CLASS / 64 && kmalloc(64, GFP_KERNEL) != nullptr; count++) {
    }
}

// Each call takes 256 bytes more of the stack, until one runs into its guard page. The depth's limit is volatile, so
// the compiler can neither see the recursion is endless nor turn it into a loop.
static volatile unsigned overflowLimit = ~0u;

[[gnu::noinline]] static unsigned overflowStack(unsigned depth) {
    volatile unsigned char room[256];
    room[0] = (unsigned char)depth;
    if (depth == overflowLimit) {
        return room[0];
    }
    return overflowStack(depth + 1) + room[0];
}

// x86's ret, what lkdtm copies as its do_nothing(): run where the page allows it, it returns, so a missing no-execute
// bit shows as the boot going on. Const, so it lies in the image's read-only data.
static const uint8_t RETURN_CODE[] = {0xc3};

// lkdtm's execute_location: the ret written where the code is not, then called.
[[gnu::noinline]] static void runAt(uint8_t *place, bool write) {
    if (place == nullptr) {
        panic("test-fault: no memory to run in");
    }
    if (write) {
        *(volatile uint8_t *)place = RETURN_CODE[0];
    }
    logInfo("test-fault: attempting bad execution at %p", (void *)place);
    ((void (*)(void))(uintptr_t)place)();
    logError("test-fault: FAIL: returned");
}

// Each case logs where it goes first, as lkdtm's. Writes put back the byte read, so a missing protection changes
// nothing but the test's result.
// WRITE_PER_CORE's target, ours, not lkdtm's: a per-core variable written without THIS_CORE, so in the template.
PER_CORE static uint8_t faultTestPerCore;

[[gnu::noinline]] static void runFaultTest(void) {
    volatile uint8_t *target = nullptr;
    uint8_t stack[16];
    switch (testFault) {
    case FAULT_WRITE_KERN:
        target = (volatile uint8_t *)(uintptr_t)&runAt;
        break;
    case FAULT_WRITE_RO:
        target = (volatile uint8_t *)(uintptr_t)RETURN_CODE;
        break;
    case FAULT_WRITE_PER_CORE:
        target = &faultTestPerCore;
        break;
    // Ours too: the kernel's code through the direct map.
    case FAULT_WRITE_DIRECT_MAP:
        target = directMapAddress(bootInfo.kernelPhysicalBase + ((uintptr_t)&runAt - bootInfo.kernelVirtualBase));
        break;
    case FAULT_EXEC_RODATA:
        runAt((uint8_t *)(uintptr_t)RETURN_CODE, false);
        return;
    case FAULT_EXEC_STACK:
        runAt(stack, true);
        return;
    case FAULT_EXEC_KMALLOC:
        runAt(kmalloc(sizeof(RETURN_CODE), GFP_KERNEL), true);
        return;
    case FAULT_EXEC_VMALLOC:
        runAt(vmalloc(PAGE_SIZE), true);
        return;
    default:
        return;
    }
    logInfo("test-fault: attempting bad write at %p", (void *)target);
    *target = *target;
    logError("test-fault: FAIL: survived bad write");
}

// Not inlined, so a test panic is two of the kernel's frames deep: the call stack shows the walk goes on.
[[gnu::noinline]] static void runPanicTests(void) {
    if (testPanicInPanic) {
        logAddConsole(&kernelLog, &panickingConsole);
        panic("test-panic-in-panic on the command line");
    }
    if (testInvalidOpcode) {
        __asm__ volatile("ud2");
    }
    // Through a volatile pointer, so the compiler cannot see the null and turn the read into a trap of its own.
    volatile uint64_t *volatile nowhere = nullptr;
    if (testNullRead) {
        (void)*nowhere;
    }
    if (testStackOverflow) {
        overflowStack(0);
    }
    if (testIdtWrite) {
        struct TableRegister idt = {};
        __asm__ volatile("sidt %0" : "=m"(idt));
        *(volatile uint8_t *)idt.base = 0;
    }
    if (testPanic) {
        panic("test-panic on the command line");
    }
    uint64_t physical = 0;
    if (testDoubleFree && buddyAllocate(&kernelMemory.buddy, 0, 0, &physical) == 0) {
        buddyFree(&kernelMemory.buddy, physical, 0);
        buddyFree(&kernelMemory.buddy, physical, 0);
    }
    // A second block keeps the slab, so the second free finds its slot free rather than the slab gone.
    void *block = testDoubleKfree ? kmalloc(8, GFP_KERNEL) : nullptr;
    if (block != nullptr && kmalloc(8, GFP_KERNEL) != nullptr) {
        kfree(block);
        kfree(block);
    }
    runCorruptLinkTest();
    void *buffer = testBadVfree ? vmalloc(PAGE_SIZE) : nullptr;
    if (buffer != nullptr) {
        vfree(buffer);
        vfree(buffer);
    }
}

// The heap round's steps: Linux's vmalloc test's smoke scale, 10,000 loops, twice.
static constexpr unsigned STRESS_HEAP_STEPS = 20'000;

static void runStressTest(void) {
    if (!testStress) {
        return;
    }
    struct MemoryStressPages pages;
    if (memoryStressPages(&kernelMemory.buddy, kernelRandom(), &pages) != 0) {
        panic("test-stress: %s: the block at %#llx, order %u, byte %zu", pages.problem,
              (unsigned long long)pages.physical, pages.order, pages.offset);
    }
    for (unsigned index = 0; index < MEMORY_STRESS_ROUNDS; index++) {
        logInfo("test-stress: order %2u: %llu blocks taken, patterned, checked, given back", pages.rounds[index].order,
                (unsigned long long)pages.rounds[index].blocks);
    }
    logInfo("test-stress: %llu pages free before, %llu after", (unsigned long long)pages.freeBefore,
            (unsigned long long)pages.freeAfter);
    struct MemoryStressHeap heap;
    if (memoryStressHeap(kernelRandom(), STRESS_HEAP_STEPS, &heap) != 0) {
        panic("test-stress: %s: %p, %zu bytes, byte %zu", heap.problem, heap.address, heap.size, heap.offset);
    }
    logInfo("test-stress: %llu kmalloc and %llu vmalloc blocks patterned, checked, freed",
            (unsigned long long)heap.kmallocs, (unsigned long long)heap.vmallocs);
    logInfo("test-stress: passed");
}

static int mapFirmware(void *, uint64_t physical, size_t size, const void **address) {
    return memoryMapFirmware(physical, size, address);
}

static void unmapFirmware(void *, const void *address) {
    memoryUnmap(address);
}

static void *allocateForAcpi(void *, size_t size) {
    return kmalloc(size, GFP_KERNEL);
}

static void freeForAcpi(void *, void *block) {
    kfree(block);
}

static void *allocateEarlyForAcpi(void *, size_t size) {
    return memoryEarlyAllocate(size);
}

// The early allocator's blocks are never given back: only acpiStart's failures free, and those few bytes stay taken.
static void freeEarlyForAcpi(void *, void *) {}

// Before the buddy, as Linux reads the MADT in setup_arch: the cores are counted from it, and memory's per-core room
// sized by that count. The kernel runs on without ACPI, as Linux does, on one core.
static void startAcpi(void) {
    const struct AcpiMemory memory = {
        .map = mapFirmware,
        .unmap = unmapFirmware,
        .allocate = allocateEarlyForAcpi,
        .free = freeEarlyForAcpi,
    };
    acpiStart(bootInfo.rsdpPhysical, &memory);
    const struct Madt *madt = acpiKernelMadt();
    smpCountCores(madt != nullptr ? madt->enabledCount : 1, madt != nullptr ? nullptr : "no MADT");
}

// Once kmalloc is up.
static void moveAcpiToKmalloc(void) {
    const struct AcpiMemory memory = {
        .map = mapFirmware,
        .unmap = unmapFirmware,
        .allocate = allocateForAcpi,
        .free = freeForAcpi,
    };
    acpiUseMemory(&memory);
}

static int mapApicPage(uint64_t physical, void **address) {
    return memoryMapRegisters(physical, PAGE_SIZE, address);
}

// ioMap maps the pages around the window and hands back the window's own address, wherever it starts in its page.
static int mapIoApic(uint64_t physical, void **window) {
    return memoryMapRegisters(physical, IOAPIC_WINDOW_SIZE, window);
}

// The FADT's SCI, unless there is none or the hardware is reduced, which has no SCI to route (Linux's
// acpi_gbl_reduced_hardware).
static int sciInterrupt(void) {
    const struct Fadt *fadt = acpiKernelFadt();
    if (fadt == nullptr || (fadt->flags & FADT_HW_REDUCED) != 0) {
        return IOAPIC_NO_SCI;
    }
    return fadt->sciInterrupt;
}

// Once ACPI's tables are read: the 8259s silenced, then the boot core's APIC, which takes every interrupt from then
// on, then the IOAPICs. Interrupts stay off but for the self-IPI's check; COM1's line is checked once the other cores
// run, so on more than one it goes to another core.
static void startInterrupts(void) {
    const struct Madt *madt = acpiKernelMadt();
    if (pic8259Silence(madt != nullptr && madt->pcatCompat)) {
        logInfo("8259: moved to vectors %#x-%#x, every line masked", (unsigned)VECTOR_ISA_FIRST,
                (unsigned)VECTOR_ISA_FIRST + 15);
    }
    const struct ApicStartup startup = {.madt = madt, .optOut = acpiX2apicOptOut(), .mapPage = mapApicPage};
    apicStart(&startup);
    irqWorkStart();
    const struct IrqLinesStartup lines = {
        .madt = madt, .sci = sciInterrupt(), .map = mapIoApic, .unmap = memoryUnmap, .cores = smpCores.possible};
    irqLinesStart(&lines);
}

// Once ACPI's tables are read, for the HPET and the PM timer's port: from here on the log's lines carry the time since
// boot.
static void startClock(void) {
    const struct Fadt *fadt = acpiKernelFadt();
    struct ClockStartup startup = {};
    if (fadt != nullptr) {
        startup = (struct ClockStartup){
            .pmTimerPort = fadt->pmTimerPort,
            .pmTimer32 = (fadt->flags & FADT_32BIT_TIMER) != 0,
        };
    }
    startup.hpet = hpetKernelStart(&(struct HpetMapping){.map = memoryMapRegisters, .unmap = memoryUnmap});
    clockStart(&startup);
    // A machine without the battery clock says so; reading for it would wait a second in vain.
    if (fadt == nullptr || (fadt->bootFlags & FADT_NO_CMOS_RTC) == 0) {
        realTimeStart(fadt != nullptr ? fadt->centuryRegister : 0);
    }
}

static void writeProtectKernel(uintptr_t start, uint64_t size, const char *what) {
    memoryWriteProtect(&kernelMemory, start, size, what);
}

// Once the clock (the waits' timeouts) and the boot core's APIC (the IPIs) run: the trampoline in place, every other
// core woken through it into its waiting room or sent INIT, before the loader's memory goes to the buddy, as firmware
// may have parked cores in what it calls usable.
static void wakeCores(void) {
    int error = kernelTrampolineStart(&(struct KernelTrampolineSetup){
        .info = &bootInfo,
        .lowTables = &kernelMemory.lowTables,
        .kernelPageTable = kernelMemory.pageTable,
        .writeProtect = writeProtectKernel,
    });
    const struct SmpWakeSetup setup = {
        .pageTable = kernelMemory.pageTable,
        .cr4 = memoryProtections(&kernelMemory),
        .now = clockNow,
        .madt = error == 0 ? acpiKernelMadt() : nullptr,
    };
    smpWakeCores(&setup);
    memoryReclaimLoader(&bootInfo, &kernelMemory);
    memoryLogCaches(&kernelMemory);
}

static volatile bool stopDeafSpinning;

// test-stop-deaf's event: a timer's interrupt never returning, as a core stuck with interrupts off.
static void stopDeafExpire(struct TimerEvent *, uint64_t) {
    stopDeafSpinning = true;
    for (;;) {
        cpuRelax();
    }
}

// Not with test-ibrs or test-wishes, whose stand-in register it is.
static bool coreNumberInTscAux(void) {
    return speculationStandInValue() == 0 && (cpuHas(CPU_RDTSCP) || cpuHas(CPU_RDPID));
}

// Linux's setup_getcpu: what RDPID and RDTSCP give programs. The GDT has the number too (arch/gdt.h).
static void tellCoreNumber(void) {
    if (coreNumberInTscAux()) {
        cpuWriteMsr(MSR_TSC_AUX, thisCoreNumber());
    }
}

// Another core's systems once the boot core says go, in the boot core's order, as Linux's start_secondary: its NMI
// state, its banks, its APIC in the boot core's mode, its irq work, its timer; then its banks' poll; then it takes
// device lines. Its random generator needs nothing: it is keyed from the base on its first use.
static void startCoreSystems(void) {
    speculationStartCore();
    tellCoreNumber();
    schedStartCore();
    nmiStart();
    mceStartThisCore();
    apicStartCore();
    irqWorkStart();
    timerStartCore();
    mceStartPolling();
    irqLinesCoreOnline(thisCoreNumber(), apicCoreId());
}

static void armStopDeaf(void *) {
    if (thisCoreNumber() == 1) {
        static struct TimerEvent deaf = {.expire = stopDeafExpire};
        timerArm(&deaf, clockNow());
    }
}

// test-stop-deaf makes CPU 1 stuck, for the backtrace, the stop and the panic after it: only now, as the boot's calls
// across cores before would wait for it for ever.
static void makeStopDeaf(void) {
    if (!testStopDeaf) {
        return;
    }
    cpuInterruptsOn();
    smpCallOthers(armStopDeaf, nullptr);
    cpuInterruptsOff();
    uint64_t end = clockNow() + TEST_WAIT_NS;
    while (!stopDeafSpinning && clockNow() < end) {
        cpuRelax();
    }
    logInfo("test-stop-deaf: CPU 1 %s with interrupts off", stopDeafSpinning ? "spins" : "never spun");
}

static void runBacktraceTest(void) {
    if (testBacktrace) {
        logInfo("test-backtrace: %s", smpBacktraceAll() ? "every core asked" : "refused");
    }
}

// test-stop stops the other cores and says what is left. The kernel's waits are Linux's 1 s and 10 ms, which a busy
// host may outlast: with every core listening the first is longer, and the NMI's cores are waited for here.
static void runStopTest(void) {
    if (!testStop) {
        return;
    }
    unsigned before = smpOnlineCount();
    if (!testStopDeaf) {
        smpStopTestWait(TEST_WAIT_NS);
    }
    bool byNmi = smpStopOtherCores();
    uint64_t end = clockNow() + TEST_WAIT_NS;
    while (smpOnlineCount() > 1 && clockNow() < end) {
        cpuRelax();
    }
    logInfo("test-stop: %u of %u cores online after the stop, %s", smpOnlineCount(), before,
            byNmi ? "some by NMI" : "no NMI needed");
    if (panicSettings.exitsQemu) {
        qemuPass();
    }
    cpuHaltForever();
}

// The random base reseeded on Linux's schedule, from the boot core's timer: one interrupt a minute, on one core.
// Linux reseeds from a workqueue; RDSEED's ~70 us move to a worker thread once phase 4 brings them (ROADMAP.md).
static void reseedExpire(struct TimerEvent *event, uint64_t nowNs) {
    kernelRandomReseed();
    timerArm(event, nowNs + randomReseedIntervalNs(nowNs));
}

static struct TimerEvent reseedEvent = {.expire = reseedExpire};

// A core's APIC ID for the shared timer's wake-up: only cores online, so known, have deadlines to wake for.
static uint32_t coreApicId(unsigned core) {
    return smpCoresKnown().apicIds[core];
}

// Once the clock and the APIC run; then the clock's refinement, which needs a timer; then the random reseed.
static void startTimers(void) {
    timerStart(&(struct TimerCores){.possible = smpCores.possible, .apicId = coreApicId});
    clockStartTimers();
    uint64_t now = clockNow();
    timerArm(&reseedEvent, now + randomReseedIntervalNs(now));
}

// Cores holding a key from before the check's reseed.
static unsigned randomStaleCores;

static void checkRandomHere(void *generation) {
    if (kernelRandom()->generation < *(const uint64_t *)generation) {
        __atomic_add_fetch(&randomStaleCores, 1, __ATOMIC_RELAXED);
    }
}

// A reseed, then every core's next use takes its generation's key or a later one (the timer may reseed again).
static void checkRandomCores(void) {
    uint64_t before = kernelRandomGeneration();
    kernelRandomReseed();
    uint64_t generation = kernelRandomGeneration();
    if (generation <= before) {
        panic("random: a reseed left the generation at %llu", (unsigned long long)generation);
    }
    if (!smpCallOthers(checkRandomHere, &generation)) {
        panic("random: the other cores could not be asked to draw");
    }
    checkRandomHere(&generation);
    uint64_t shown = __atomic_load_n(&kernelClockPage.randomGeneration, __ATOMIC_RELAXED);
    // 0 with vdso=0.
    if (shown != 0 && shown < generation) {
        panic("random: programs shown generation %llu, not %llu", (unsigned long long)shown,
              (unsigned long long)generation);
    }
    unsigned stale = __atomic_load_n(&randomStaleCores, __ATOMIC_RELAXED);
    if (stale != 0) {
        panic("random: %u of %u cores kept a key from before the reseed", stale, smpOnlineCount());
    }
    logInfo("random: reseeded; all %u cores took the new key on their next use", smpOnlineCount());
}

// Cores telling programs another number than their own.
static unsigned misnumberedCores;

static void checkCoreNumberHere(void *) {
    unsigned core = thisCoreNumber();
    if (gdtCoreNumber() != core || (coreNumberInTscAux() && cpuReadMsr(MSR_TSC_AUX) != core)) {
        __atomic_add_fetch(&misnumberedCores, 1, __ATOMIC_RELAXED);
    }
}

// No line when right: the screen tests' rows are full.
static void checkCoreNumbers(void) {
    if (!smpCallOthers(checkCoreNumberHere, nullptr)) {
        panic("getcpu: the other cores could not be asked for their numbers");
    }
    checkCoreNumberHere(nullptr);
    unsigned wrong = __atomic_load_n(&misnumberedCores, __ATOMIC_RELAXED);
    if (wrong != 0) {
        panic("getcpu: %u of %u cores tell programs a wrong number", wrong, smpOnlineCount());
    }
}

// Each other core's timer, proven: an event 1 ms ahead on each, on its own timer or woken by the shared one.
static constexpr uint64_t TIMER_CHECK_AHEAD_NS = 1'000'000;
// As kernel_timer.c's check: only a dead timer should reach it.
static constexpr uint64_t TIMER_CHECK_WAIT_NS = 10'000'000'000;
static unsigned timerFiredCores;

static void timerCheckExpire(struct TimerEvent *, uint64_t) {
    __atomic_add_fetch(&timerFiredCores, 1, __ATOMIC_RELAXED);
}

PER_CORE static struct TimerEvent timerCheckEvent = {.expire = timerCheckExpire};

static void armTimerCheck(void *) {
    timerArm(THIS_CORE_POINTER(timerCheckEvent), clockNow() + TIMER_CHECK_AHEAD_NS);
}

static void checkTimerCores(void) {
    unsigned others = smpOnlineCount() - 1;
    if (others == 0) {
        return;
    }
    if (!smpCallOthers(armTimerCheck, nullptr)) {
        panic("timer: the other cores could not be asked to arm an event");
    }
    uint64_t end = clockNow() + TIMER_CHECK_WAIT_NS;
    while (__atomic_load_n(&timerFiredCores, __ATOMIC_RELAXED) < others && clockNow() < end) {
        cpuRelax();
    }
    unsigned fired = __atomic_load_n(&timerFiredCores, __ATOMIC_RELAXED);
    if (fired != others) {
        panic("timer: an event 1 ms ahead fired on %u of %u other cores", fired, others);
    }
    logInfo("timer: an event 1 ms ahead fired on each of %u other cores", others);
}

// The slab's drain, the TLB's flush, the random reseed, the cores' numbers and the timers across cores, checked. The
// boot core runs with interrupts off until it idles; the call across cores needs them on, as Linux's boot has.
static void checkCores(void) {
    cpuInterruptsOn();
    memoryCheckCoresDrain(&kernelMemory);
    memoryCheckCoresFlush(&kernelMemory);
    memoryCheckCoresFreeInInterrupts(&kernelMemory);
    checkRandomCores();
    checkCoreNumbers();
    checkTimerCores();
    cpuInterruptsOff();
}

// Interrupts on for a moment, so work an NMI queued (its lines) runs.
static void takeQueuedInterrupts(void) {
    cpuInterruptsOn();
    for (unsigned i = 0; i < IRQ_WAIT_POLLS; i++) {
        cpuRelax();
    }
    cpuInterruptsOff();
}

static void runNmiWaitTest(void) {
    if (!testNmiWait) {
        return;
    }
    logInfo("test-nmi-wait: waiting for an NMI");
    while (nmiCount() == 0) {
        cpuWaitForInterrupt();
    }
    takeQueuedInterrupts();
    logInfo("test-nmi-wait: an NMI taken, the boot goes on");
}

static void runMceWaitTest(void) {
    if (!testMceWait) {
        return;
    }
    logInfo("test-mce-wait: waiting for a machine check");
    while (mceLogged() == 0) {
        cpuWaitForInterrupt();
    }
    logInfo("test-mce-wait: the banks' error logged, the boot goes on");
}

static void runMceTwiceTest(void) {
    if (!testMceTwice) {
        return;
    }
    logInfo("test-mce-twice: waiting for a machine check");
    while (mceExceptions() == 0) {
        cpuWaitForInterrupt();
    }
    logInfo("test-mce-twice: one survived, waiting for a second");
    while (mceExceptions() == 1) {
        cpuWaitForInterrupt();
    }
    logInfo("test-mce-twice: a second survived: MCIP was cleared");
}

// The iret frame lies just above the frame C is given (interrupt_stubs.S): once a nested NMI has come, it returns to
// the entry's repeat, no longer to the interrupted code.
static volatile unsigned nestedRuns;
static volatile unsigned nestedDepth;
static volatile unsigned nestedDeepest;
static volatile bool nestedSeen;

static int nestedNmiHandler(enum NmiType, struct InterruptFrame *frame) {
    if (nestedRuns >= 2) {
        return NMI_DONE;
    }
    nestedDepth++;
    nestedDeepest = nestedDepth > nestedDeepest ? nestedDepth : nestedDeepest;
    if (++nestedRuns == 1) {
        apicSendNmi(apicCoreId());
        cpuReturnToSelf();
        for (unsigned i = 0; i < IRQ_WAIT_POLLS && !nestedSeen; i++) {
            nestedSeen = *(const uint64_t *)(frame + 1) != frame->rip;
            cpuRelax();
        }
    }
    nestedDepth--;
    return NMI_HANDLED;
}

static void runNestedNmiTest(void) {
    if (!testNestedNmi) {
        return;
    }
    static struct NmiAction action = {.handler = nestedNmiHandler, .name = "nestedNmiHandler"};
    nmiRegister(&nmiHandlers, NMI_LOCAL, &action, true);
    apicSendNmi(apicCoreId());
    for (unsigned i = 0; i < IRQ_WAIT_POLLS && nestedRuns < 2; i++) {
        cpuRelax();
    }
    takeQueuedInterrupts();
    if (nestedRuns != 2 || nestedDeepest != 1 || !nestedSeen) {
        panic("test-nested-nmi: %u runs, %u deep at most, nested %s", nestedRuns, nestedDeepest,
              nestedSeen ? "yes" : "no");
    }
    logInfo("test-nested-nmi: a second NMI came inside the first and ran after it, never inside");
}

static void runThreadTests(void) {
    if (testThreads) {
        threadTestTurns();
    }
    if (testThreadPanic) {
        threadTestPanic();
    }
    if (testThreadOverflow) {
        threadTestOverflow();
    }
    if (testPreempt) {
        threadTestPreempt();
    }
    if (testSpaces) {
        threadTestSpaces(&kernelMemory.spaces);
    }
    if (testUser) {
        userTestPrograms(&kernelMemory.spaces);
        if (testSpeculation.wishes) {
            userTestWishes(&kernelMemory.spaces);
        }
    }
    if (testEntryDebug) {
        userTestEntryDebug(&kernelMemory.spaces);
    }
    if (testElf) {
        userTestElf(&bootInfo, testElfSkipped);
    }
    if (testWake) {
        threadTestWake();
    }
    if (testBalance) {
        threadTestBalance();
    }
    if (testWakeStress) {
        threadTestWakeStress();
    }
}

static volatile bool idleTestWoke;

static void idleTestExpire(struct TimerEvent *, uint64_t) {
    idleTestWoke = true;
}

// Nothing to run until the scheduler: the core halts, interrupts on, and only a due event or a device wakes it; no
// tick. With test-idle, an event 1.5 s on ends the boot test.
[[noreturn]] static void idleForever(bool exitAfterTest) {
    static struct TimerEvent idleTest = {.expire = idleTestExpire};
    uint64_t start = clockNow();
    uint64_t lastTry = start + TEST_WAIT_NS;
    if (testIdle) {
        timerArm(&idleTest, start + TEST_IDLE_NS);
    }
    for (;;) {
        if (idleTestWoke) {
            idleTestWoke = false;
            uint64_t now = clockNow();
            if (now - start >= TEST_IDLE_NS + TEST_IDLE_LATE_NS && now < lastTry) {
                start = now;
                timerArm(&idleTest, start + TEST_IDLE_NS);
            } else {
                logInfo("test-idle: woken from halt by the timer after %llu ms",
                        (unsigned long long)((now - start) / 1'000'000));
                if (exitAfterTest) {
                    qemuPass();
                }
            }
        }
        schedIdle();
        smpIdleCheck();
        cpuWaitForInterrupt();
    }
}

// Once vmalloc is up: until then a #DF runs on the stack that broke, so a boot stack overflow resets the machine.
static void startExceptionStacks(void) {
    nmiStart();
    int error = exceptionsStartStacks(THIS_CORE_POINTER(coreTables), THIS_CORE(perCoreOffset));
    if (error != 0) {
        panic("no IST stacks (error %d)", error);
    }
    logInfo("IST: #DF, NMI, #DB, #MC each on its own %zu KiB stack, a guard page below it",
            (size_t)EXCEPTION_STACK_SIZE / 1024);
    logInfo("NMI: Linux's nested-NMI entry; an NMI let in by an IRET in the handler runs after it");
}

// Linux's lines for the vector registers' saving (fpu/xstate.c, fpu/init.c), without the boot prefix, as Linux's.
static void logFpu(void) {
    if (fpuKernel.method == FPU_FXSAVE) {
        logWriteTo(&kernelLog, LOG_INFO, "x86/fpu: x87 FPU will use FXSAVE");
        return;
    }
    logWriteTo(&kernelLog, LOG_INFO,
               "x86/fpu: Enabled xstate features 0x%llx, context size is %u bytes, using '%s' format.",
               (unsigned long long)fpuKernel.features, fpuKernel.size, fpuFormatName(&fpuKernel));
}

// Whether each console started.
static bool serialStarted;
static bool screenStarted;

// The boot's second half, on the kernel's own stack: the switch to the kernel's tables, the console moved to the
// screen's new address before anything is drawn, then the boot tests. The boot
// test passes when the serial and screen consoles started, so the hand-over passed its checks and kept its screen: QEMU
// always has both, so a lost one there is a check refusing a good one.
[[noreturn]] static void kernelMainOnOwnStack(void) {
    exceptionsWatchTask(kernelMemory.bootStackBottom, kernelMemory.bootStackTop);
    panicSettings.stackTopOf = exceptionsStackTop;
    panicSetup(&panicSettings);
    ptrdiff_t screenOffset = (char *)kernelMemory.framebuffer - (char *)bootInfo.framebuffer.address;
    memorySwitch(&bootInfo, &kernelMemory);
    if (screenStarted) {
        consoleMoveScreen(&screen, screenOffset);
    }
    memoryLogSwitch(&kernelMemory);
    // Only here can the code be written: the direct map is the kernel's own, and not yet read-only over the code.
    patchKernelCode(&bootInfo, &(struct KernelPatches){
                                   .features = (kernelMemory.smap ? 1u << PATCH_SMAP : 0) | speculationPatches(),
                                   .form = speculationIndirectForm(),
                                   .avoidFirstHalf = speculationAvoidsFirstHalf(),
                                   .returnForm = speculationReturnForm(),
                                   .safeReturn = kernelMemory.safeReturn,
                               });
    startAcpi();
    memoryStartPages(&bootInfo, &kernelMemory);
    isolationStart(&kernelMemory);
    limitsSetDefaults(kernelMemory.ramPages);
    execStart(&kernelMemory.spaces, cpuHas(CPU_RDPID) && coreNumberInTscAux());
    moveAcpiToKmalloc();
    // Here, as memory's stats are its last lines to show: whatever starts later would push the banner off the screen.
    runScreenTest();
    startExceptionStacks();
    // Before the data read-only after init is sealed: the hook is there.
    exceptionsSetUserFault(syscallUserFault);
    exceptionsSetPageFault(syscallPageFault);
    logFpu();
    schedStartCore();
    logInfo("sched: %s the boot core's idle thread; threads on %llu KiB stacks, %zu freed ones kept a core",
            currentThread()->name, (unsigned long long)KERNEL_STACK_SIZE / 1024, STACK_CACHE_SIZE);
    mceStart();
    memoryProtectAfterInit(&bootInfo, &kernelMemory);
    startClock();
    startInterrupts();
    if (testMtrrCheck) {
        mtrrKernelTestCheck();
    }
    wakeCores();
    isolationCheck(&kernelMemory);
    patchReport(&bootInfo.symbols);
    speculationReport();
    startTimers();
    mceStartPolling();
    panicSettings.stopOtherCores = smpStopOtherCores;
    panicSettings.backtraceOthers = smpBacktraceOthersForPanic;
    panicSettings.reportBacktraces = smpBacktraceReportForPanic;
    panicSetup(&panicSettings);
    smpStartCores(&(struct SmpStartSetup){
        .systems = startCoreSystems,
        .idle = schedIdle,
        .now = clockNow,
        .tscHz = clockHz(),
        .tscReliable = clockTscReliable(),
        .tscTest = testTscSync && clockOnTsc(),
    });
    mtrrKernelWarn();
    schedStartCores();
    checkCores();
    irqLinesCheckSerial(&com1);
    runNmiWaitTest();
    runMceWaitTest();
    runMceTwiceTest();
    runNestedNmiTest();
    if (testSafeReturn) {
        safeReturnTest(speculationReturnForm(), kernelMemory.safeReturn);
    }
    makeStopDeaf();
    runBacktraceTest();
    runStopTest();
    runThreadTests();
    runPanicTests();
    runFaultTest();
    runStressTest();
    // Last, so no boot test's line comes between commands: listening, a boot test waits for `quit` or the runner's
    // time limit.
    bool listening = commandsStart(&(struct CommandsSetup){
        .port = &com1,
        .tables = allSettings,
        .tableCount = allSettingsCount,
        .memory = &kernelMemory,
        .exitsQemu = panicSettings.exitsQemu,
    });
    bool passed = serialStarted && screenStarted && panicSettings.exitsQemu;
    if (passed && !testIdle && !listening) {
        qemuPass();
    }
    idleForever(passed && !listening);
}

// Where a trace may find a core: its page's symbols are the image's, not those of where it runs.
static void nameSafeReturn(void) {
    static const char NAME[] = "safeReturn";
    if (kernelMemory.safeReturn != 0) {
        symbolsAddLate(&bootInfo.symbols, kernelMemory.safeReturn, SAFE_RETURN_SECOND_PAGE + PAGE_SIZE, SYMBOL_FUNCTION,
                       NAME, sizeof(NAME) - 1);
    }
}

// The boot's first half, on the loader's stack: the log, the hand-over, the settings, the consoles and the kernel's
// page tables, built; then the move to the kernel's own stack, as the loader's lies in memory the switch unmaps.
[[noreturn]] void kernelMain(void) {
    clockMarkBoot();
    // Our GDT first thing, as Limine's lies in memory the buddy takes back. GS only then: loading its null selector
    // clears its base on Intel.
    uintptr_t perCore = perCoreMakeBoot();
    struct CpuTables *tables = perCoreIn(perCore, &coreTables);
    cpuTablesInit(tables, 0);
    cpuTablesLoad(tables);
    perCoreUse(perCore);
    exceptionsStart();
    // Sorted while the data read-only after init is still writable; before any user copy can fault.
    size_t fixupCount = (size_t)(exceptionTableEnd - exceptionTableStart);
    exceptionTableSort(exceptionTableStart, fixupCount);
    exceptionsSetFixups(exceptionTableStart, fixupCount);
    syscallStartCore(&tables->tss, cpuIsIntel());
    fpuStartBoot(true);
    // The walk's top is this frame: its two words are the loader's frame pointer and return address, never read.
    panicSettings = (struct PanicSetup){
        .codeStart = (uintptr_t)kernelCodeStart,
        .codeEnd = (uintptr_t)kernelCodeEnd,
        .stackTop = (uintptr_t)__builtin_frame_address(0),
    };
    panicSetup(&panicSettings);
    // The first lines, at Linux's level for its banner (start_kernel's pr_notice), without the boot prefix; they wait
    // in the log's ring until a console starts.
    logWriteTo(&kernelLog, LOG_NOTICE, "%s", kernelBanner);
    logWriteTo(&kernelLog, LOG_NOTICE, "Hello!");
    serialStarted = startSerialConsole();
    logInfo("GDT: Linux's layout, kernel code %#x, user code %#x; TSS loaded", (unsigned)SELECTOR_KERNEL_CODE,
            (unsigned)SELECTOR_USER_CODE);
    logInfo("IDT: %u interrupt gates, each vector its own stub", (unsigned)IDT_VECTORS);
    int error = bootReadHandOver(&bootInfo);
    if (error != 0) {
        panic("hand-over refused: %s (error %d)", bootInfo.refusal, error);
    }
    panicSettings.symbols = &bootInfo.symbols;
    panicSetup(&panicSettings);
    logHandOver(&bootInfo);
    int settingsError = applySettings(&bootInfo);
    screenStarted = startScreenConsole(&bootInfo);
    panicSettings.screen = screenStarted ? &panicScreen : nullptr;
    panicSettings.exitsQemu = testExit;
    panicSetup(&panicSettings);
    if (settingsError != 0) {
        panicTooManyWords(&unknownWords);
    }
    if (perCoreCheck() != 0) {
        panic("per-core: the boot core's copy not reached through GS");
    }
    logInfo("per-core: %zu B a core; the boot core's copy reached through GS, checked", perCoreSize());
    // Random numbers before memory: KASLR places memory's regions with them.
    kernelRandomStart();
    const struct CpuIdentity cpu = speculationReadCpu();
    isolationDecide(&kernelMemory, &cpu);
    speculationDecide(&cpu, kernelMemory.isolated, testSpeculation);
    tellCoreNumber();
    kernelMemory.wantsSafeReturn = speculationReturnForm() == RETURN_SAFE_ZEN4;
    memoryStart(&bootInfo, &kernelMemory);
    nameSafeReturn();
    cpuSwitchStack(kernelMemory.bootStackTop, kernelMainOnOwnStack);
}
