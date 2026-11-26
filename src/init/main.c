// The kernel's entry, called by the boot loader: it brings each system up in order (docs/architecture/build.md), then
// halts until there is more to run.
#include <stdint.h>

#include "arch/cpu.h"
#include "arch/qemu.h"
#include "boot/boot.h"
#include "init/version.h"
#define LOG_PREFIX "boot: "
#include "arch/paging.h"
#include "log/console.h"
#include "log/log.h"
#include "log/panic.h"
#include "log/picture.h"
#include "log/serial.h"
#include "mm/direct_map.h"
#include "mm/early.h"
#include "mm/layout.h"
#include "settings/settings.h"

// The boot tests' switches (the Makefile's BOOT_TESTS), as settings. test-exit ends QEMU with a code the runner reads
// (arch/qemu.h); only then, as on a real PC the port may be another device's. test-panic panics on purpose;
// test-panic-in-panic adds a console that panics while the panic prints on it. test-screen logs a line at three
// levels and waits, not exiting, so the runner can take the screen's picture.
static bool testExit;
static bool testPanic;
static bool testPanicInPanic;
static bool testScreen;
static const struct Setting TEST_SETTINGS[] = {
    {.name = "test-exit", .type = SETTING_BOOL, .variable = &testExit},
    {.name = "test-panic", .type = SETTING_BOOL, .variable = &testPanic},
    {.name = "test-panic-in-panic", .type = SETTING_BOOL, .variable = &testPanicInPanic},
    {.name = "test-screen", .type = SETTING_BOOL, .variable = &testScreen},
};

static constexpr uint64_t BYTES_PER_MIB = 1024 * 1024;

// The linker script's: where the kernel's code starts and ends (src/arch/kernel.ld).
extern const char kernelCodeStart[];
extern const char kernelCodeEnd[];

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

// The early allocator's lists, static: about 10 KB.
static struct EarlyMemory earlyMemory;
static struct EarlyTables earlyTables = {.early = &earlyMemory};
// The kernel's own top-level page table, built here and switched to later (docs/architecture/memory.md).
static uint64_t kernelPageTable;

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

// Every system's settings, each table named once (docs/architecture/settings.md). Before the screen console starts,
// so its font and the log's level apply to it. 0, or -E2BIG past init's limits, a panic once the screen shows it.
static int applySettings(const struct BootInfo *info) {
    if (info->commandLineCut) {
        logWarning("command line cut at %zu bytes, Linux's limit", COMMAND_LINE_SIZE - 1);
    }
    const struct SettingsTable tables[] = {logSettings, fontSettings, SETTINGS_TABLE(TEST_SETTINGS)};
    size_t tableCount = sizeof(tables) / sizeof(tables[0]);
    if (settingsCheckTables(tables, tableCount) != 0) {
        panic("a setting's name is declared twice");
    }
    return settingsApply(info->commandLine, tables, tableCount, &settingsReport, &unknownWords);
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

// Not inlined, so a test panic is two of the kernel's frames deep: the call stack shows the walk goes on.
[[gnu::noinline]] static void runPanicTests(void) {
    if (testPanicInPanic) {
        logAddConsole(&kernelLog, &panickingConsole);
        panic("test-panic-in-panic on the command line");
    }
    if (testPanic) {
        panic("test-panic on the command line");
    }
}

// The kernel's own tables, through the loader's direct map: the direct map of RAM in the largest pages the CPU has.
// Read back at the physical address of the hand-over's copy, which lies in the kernel's own RAM, so the walk is
// checked on the real memory map. A failure panics: the kernel cannot run on without its tables.
static void buildPageTables(const struct BootInfo *info) {
    earlyTables.directMapOffset = info->directMapOffset;
    struct PageTableMemory memory = earlyPageTableMemory(&earlyTables);
    uint64_t freeBefore = earlyMemoryFreeBytes(&earlyMemory);
    int error = pageTableCreate(&memory, &kernelPageTable);
    uint64_t largestPage = cpuHas1GPages() ? PAGE_SIZE_1G : PAGE_SIZE_2M;
    uint64_t mappedBytes = 0;
    if (error == 0) {
        error = directMapBuild(&memory, kernelPageTable, info->memoryRegions, info->memoryRegionCount, largestPage,
                               &mappedBytes);
    }
    if (error != 0) {
        panic("direct map not built (error %d)", error);
    }
    uint64_t physical = info->kernelPhysicalBase + ((uintptr_t)info - info->kernelVirtualBase);
    struct PageTranslation translation = {};
    error = pageTableTranslate(&memory, kernelPageTable, DIRECT_MAP_START + physical, &translation);
    if (error != 0 || translation.physical != physical) {
        panic("direct map reads back wrong at %llx (error %d)", (unsigned long long)physical, error);
    }
    logInfo("direct map: %llu MiB in %llu KiB of tables, pages up to %s",
            (unsigned long long)(mappedBytes / BYTES_PER_MIB),
            (unsigned long long)((freeBefore - earlyMemoryFreeBytes(&earlyMemory)) / 1024),
            largestPage == PAGE_SIZE_1G ? "1 GiB" : "2 MiB");
}

// The boot test passes when the serial and screen consoles started, so the hand-over passed its checks and kept its
// screen: QEMU always has both, so a lost one there is a check refusing a good one.
[[noreturn]] void kernelMain(void) {
    // The walk's top is this frame: its two words are the loader's frame pointer and return address, never read.
    struct PanicSetup setup = {
        .codeStart = (uintptr_t)kernelCodeStart,
        .codeEnd = (uintptr_t)kernelCodeEnd,
        .stackTop = (uintptr_t)__builtin_frame_address(0),
    };
    panicSetup(&setup);
    // The first lines, at Linux's level for its banner (start_kernel's pr_notice), without the boot prefix; they wait
    // in the log's ring until a console starts.
    logWriteTo(&kernelLog, LOG_NOTICE, "%s", kernelBanner);
    logWriteTo(&kernelLog, LOG_NOTICE, "Hello!");
    bool serialStarted = startSerialConsole();
    int error = bootReadHandOver(&bootInfo);
    if (error != 0) {
        panic("hand-over refused: %s (error %d)", bootInfo.refusal, error);
    }
    setup.symbols = &bootInfo.symbols;
    panicSetup(&setup);
    logHandOver(&bootInfo);
    int settingsError = applySettings(&bootInfo);
    bool screenStarted = startScreenConsole(&bootInfo);
    setup.screen = screenStarted ? &panicScreen : nullptr;
    setup.exitsQemu = testExit;
    panicSetup(&setup);
    if (settingsError != 0) {
        panicTooManyWords(&unknownWords);
    }
    earlyMemoryInit(&earlyMemory, bootInfo.memoryRegions, bootInfo.memoryRegionCount);
    logInfo("early allocator: %llu MiB above 1 MiB",
            (unsigned long long)(earlyMemoryFreeBytes(&earlyMemory) / BYTES_PER_MIB));
    buildPageTables(&bootInfo);
    runPanicTests();
    runScreenTest();
    if (serialStarted && screenStarted && setup.exitsQemu) {
        qemuExit(QEMU_EXIT_PASSED);
    }
    cpuHaltForever();
}
