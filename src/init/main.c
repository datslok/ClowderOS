// The kernel's entry, called by the boot loader. For now it sets up the panic, starts the serial console, reads the
// hand-over, logs it and halts; phase 1 brings each system up here.
#include <stdint.h>

#include "arch/cpu.h"
#include "arch/qemu.h"
#include "boot/boot.h"
#include "lib/command_line.h"
#define LOG_PREFIX "boot: "
#include "log/console.h"
#include "log/log.h"
#include "log/panic.h"
#include "log/picture.h"
#include "log/serial.h"

// The boot tests' switches (the Makefile's BOOT_TESTS). test-exit ends QEMU with a code the runner reads
// (arch/qemu.h); only then, as on a real PC the port may be another device's. test-panic panics on purpose;
// test-panic-in-panic adds a console that panics while the panic prints on it.
static constexpr char TEST_EXIT_SETTING[] = "test-exit";
static constexpr char TEST_PANIC_SETTING[] = "test-panic";
static constexpr char TEST_PANIC_IN_PANIC_SETTING[] = "test-panic-in-panic";
// test-screen logs a line at three levels and waits, not exiting, so the runner can take the screen's picture.
static constexpr char TEST_SCREEN_SETTING[] = "test-screen";

static constexpr uint64_t BYTES_PER_MIB = 1024 * 1024;

// The linker script's: where the kernel's code starts and ends (src/arch/kernel.ld).
extern const char kernelCodeStart[];
extern const char kernelCodeEnd[];

// Static, not on the stack: about 14 KB, and Limine's stack is only promised 64 KB.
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
}

// The font by the upright screen's size (8x16, or 16x32 on big screens); the boot's lines so far replay from the
// log's ring when the screen is added, as on the serial port.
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
static void runScreenTest(const char *commandLine) {
    if (!commandLineHas(commandLine, TEST_SCREEN_SETTING)) {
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
[[gnu::noinline]] static void runPanicTests(const char *commandLine) {
    if (commandLineHas(commandLine, TEST_PANIC_IN_PANIC_SETTING)) {
        logAddConsole(&kernelLog, &panickingConsole);
        panic("test-panic-in-panic on the command line");
    }
    if (commandLineHas(commandLine, TEST_PANIC_SETTING)) {
        panic("test-panic on the command line");
    }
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
    bool serialStarted = startSerialConsole();
    int error = bootReadHandOver(&bootInfo);
    if (error != 0) {
        panic("hand-over refused: %s (error %d)", bootInfo.refusal, error);
    }
    logHandOver(&bootInfo);
    bool screenStarted = startScreenConsole(&bootInfo);
    setup.screen = screenStarted ? &panicScreen : nullptr;
    setup.exitsQemu = commandLineHas(bootInfo.commandLine, TEST_EXIT_SETTING);
    panicSetup(&setup);
    runPanicTests(bootInfo.commandLine);
    runScreenTest(bootInfo.commandLine);
    if (serialStarted && screenStarted && setup.exitsQemu) {
        qemuExit(QEMU_EXIT_PASSED);
    }
    cpuHaltForever();
}
