#include "log/panic.h"

#include "arch/cpu.h"
#include "arch/frames.h"
#include "arch/interrupt_flag.h"
#include "arch/qemu.h"
#include "lib/format.h"
#include "log/deferred.h"

// The user's idea: a cat pushing the kernel off the edge of a table. Plain ASCII, for any serial terminal.
static const char *const CAT[] = {
    "      /\\_/\\",
    "     ( o.o )",
    "      > ^ <  __________",
    "     /     \\|[ kernel ]|  *nudge*",
    "  ==(__|__)==============.",
    "                         |   [ kernel ]",
    "                         |         \\",
    "                         |       *crash*",
};

static const char NESTED_PANIC[] = "Kernel panic in the panic: ";

static struct PanicSetup settings;
static int depth;
// Static, as Linux's panic buffer: the stack may be nearly full when a panic comes.
static char message[LOG_LINE_MAX];
static char nestedLine[LOG_LINE_MAX];

void panicSetup(const struct PanicSetup *setup) {
    settings = *setup;
}

// Linux's %pB: the return address less 1 is looked up, as a call that is a function's last instruction returns to
// the next function's first byte; the offset printed is the address's own.
static void writeFrame(struct Log *log, size_t frame, uintptr_t address, const struct SymbolTable *symbols) {
    const struct Symbol *symbol = symbols != nullptr && address != 0 ? symbolsFind(symbols, address - 1) : nullptr;
    if (symbol == nullptr) {
        logWriteTo(log, LOG_EMERG, " #%zu %p", frame, (void *)address);
        return;
    }
    logWriteTo(log, LOG_EMERG, " #%zu %p %s+%#llx/%#llx", frame, (void *)address, symbolsName(symbols, symbol),
               (unsigned long long)(address - symbol->address), (unsigned long long)symbol->size);
}

void panicReport(struct Log *log, const char *text, const uintptr_t *returnAddresses, size_t frameCount,
                 const struct SymbolTable *symbols, const struct PanicScreen *screen) {
    logPanicMode(log);
    logWriteTo(log, LOG_EMERG, "Kernel panic - not syncing: %s", text);
    uint64_t catFrom = log->buffer.nextSequence;
    for (size_t line = 0; line < sizeof(CAT) / sizeof(CAT[0]); line++) {
        logWriteTo(log, LOG_EMERG, "%s", CAT[line]);
    }
    uint64_t catTo = log->buffer.nextSequence;
    if (frameCount == 0) {
        logWriteTo(log, LOG_EMERG, "Call trace: none found");
    } else {
        logWriteTo(log, LOG_EMERG, "Call trace:");
    }
    for (size_t frame = 0; frame < frameCount; frame++) {
        writeFrame(log, frame, returnAddresses[frame], symbols);
    }
    if (screen != nullptr) {
        panicScreenShow(screen, log, text, catFrom, catTo);
    }
    logWriteTo(log, LOG_EMERG, "---[ end Kernel panic - not syncing: %s ]---", text);
}

// Copies text after length bytes of line, up to room bytes in all; returns the new length. No formatting: the nested
// panic's line is put together by hand.
static size_t appendText(char *line, size_t length, size_t room, const char *text) {
    while (*text != '\0' && length < room) {
        line[length++] = *text++;
    }
    return length;
}

[[noreturn]] static void stop(void) {
    if (settings.exitsQemu) {
        qemuExit(QEMU_EXIT_PANICKED);
    }
    cpuHaltForever();
}

// A panic while panicking means the log or a console may be what broke: the format goes out unformatted, straight to
// the consoles, as FreeBSD prints a nested panic's message raw. One write of the whole line, so a console that panics
// on it cannot cut it short for the others; only once, as a console panicking again just stops.
[[noreturn]] static void panicAgain(const char *format) {
    if (depth == 2) {
        size_t length = appendText(nestedLine, 0, sizeof(nestedLine) - 1, NESTED_PANIC);
        length = appendText(nestedLine, length, sizeof(nestedLine) - 1, format);
        nestedLine[length++] = '\n';
        logWriteRaw(&kernelLog, nestedLine, length);
    }
    stop();
}

const struct PanicSetup *panicCurrentSetup(void) {
    return &settings;
}

[[noreturn]] static void panicList(uintptr_t framePointer, const char *format, va_list arguments) {
    cpuInterruptsOff();
    depth++;
    if (depth > 1) {
        panicAgain(format);
    }
    formatTextList(message, sizeof(message), format, arguments);
    logPanicMode(&kernelLog);
    deferredLogFlushAll(&kernelLog);
    struct FrameBounds bounds = {
        .low = framePointer,
        .high = settings.stackTop,
        .codeStart = settings.codeStart,
        .codeEnd = settings.codeEnd,
    };
    uintptr_t returnAddresses[PANIC_FRAMES_MAX];
    size_t frameCount = framesWalk(framePointer, &bounds, returnAddresses, PANIC_FRAMES_MAX);
    panicReport(&kernelLog, message, returnAddresses, frameCount, settings.symbols, settings.screen);
    stop();
}

void panic(const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    // From this function's own frame: the first return address is into its caller.
    panicList((uintptr_t)__builtin_frame_address(0), format, arguments);
}

void panicFrom(uintptr_t framePointer, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    panicList(framePointer, format, arguments);
}
