#include "log/panic.h"

#include "arch/cpu.h"
#include "arch/frames.h"
#include "arch/interrupt_flag.h"
#include "arch/per_core.h"
#include "arch/qemu.h"
#include "lib/errno.h"
#include "lib/format.h"
#include "lib/value.h"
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
// The panicking core (Linux's panic_cpu), and how deep in panics it is: only that core changes depth.
static int panicCore = -1;
static int depth;
// Static, as Linux's panic buffer: the stack may be nearly full when a panic comes.
static char message[LOG_LINE_MAX];
static char nestedLine[LOG_LINE_MAX];

void panicSetup(const struct PanicSetup *setup) {
    settings = *setup;
}

// Linux's panic_print, which panic_sys_info= sets too; a 64-bit word, as Linux's unsigned long.
static uint64_t sysInfo;

// Linux's si_names (lib/sys_info.c), by bit; SYS_INFO_PANIC_CONSOLE_REPLAY's is empty, so no name sets it.
static const char *const SYS_INFO_NAMES[] = {"tasks",  "mem", "timers", "locks",
                                             "ftrace", "",    "all_bt", "blocked_tasks"};

// Linux's sys_info_parse_param: the names replace what was set; an unknown one is skipped, and the first empty one
// ends the list, as its strsep loop does.
static int setSysInfo(void *variable, const char *value, size_t length) {
    if (value == nullptr) {
        return -EINVAL;
    }
    uint64_t bits = 0;
    size_t start = 0;
    while (start <= length) {
        size_t end = start;
        while (end < length && value[end] != ',') {
            end++;
        }
        if (end == start) {
            break;
        }
        for (size_t bit = 0; bit < sizeof(SYS_INFO_NAMES) / sizeof(SYS_INFO_NAMES[0]); bit++) {
            if (valueIs(value + start, end - start, SYS_INFO_NAMES[bit])) {
                bits |= 1ull << bit;
            }
        }
        start = end + 1;
    }
    *(uint64_t *)variable = bits;
    return 0;
}

// Linux's panic_print_set and its sysctl's handler: the deprecation said once (pr_info_once), however often it is
// set, before the number is read.
static int setPrint(void *variable, const char *value, size_t length) {
    static bool deprecationSaid;
    if (!deprecationSaid) {
        deprecationSaid = true;
        // clang-format off
        logWriteTo(&kernelLog, LOG_INFO,
                   "Kernel: The 'panic_print' parameter is now deprecated. Please use 'panic_sys_info' and "
                   "'panic_console_replay' instead.");
        // clang-format on
    }
    if (value == nullptr) {
        return -EINVAL;
    }
    return valueParseUnsigned(value, length, variable);
}

static const struct Setting PANIC_INFO_SETTINGS[] = {
    {.name = "panic_print", .type = SETTING_HANDLER, .variable = &sysInfo, .handler = setPrint},
    {.name = "sysctl.kernel.panic_print", .type = SETTING_HANDLER, .variable = &sysInfo, .handler = setPrint},
    {.name = "panic_sys_info", .type = SETTING_HANDLER, .variable = &sysInfo, .handler = setSysInfo},
    {.name = "sysctl.kernel.panic_sys_info", .type = SETTING_HANDLER, .variable = &sysInfo, .handler = setSysInfo},
};
const struct SettingsTable panicInfoSettings = SETTINGS_TABLE(PANIC_INFO_SETTINGS);

uint64_t panicSysInfo(void) {
    return sysInfo;
}

int panicCoreNow(void) {
    return __atomic_load_n(&panicCore, __ATOMIC_ACQUIRE);
}

// Linux's %pB: the return address less 1 is looked up, as a call that is a function's last instruction returns to
// the next function's first byte; the offset printed is the address's own.
static void writeFrame(struct Log *log, int level, size_t frame, uintptr_t address, const struct SymbolTable *symbols) {
    const struct Symbol *symbol = symbols != nullptr && address != 0 ? symbolsFind(symbols, address - 1) : nullptr;
    if (symbol == nullptr) {
        logWriteTo(log, level, " #%zu %p", frame, (void *)address);
        return;
    }
    logWriteTo(log, level, " #%zu %p %s+%#llx/%#llx", frame, (void *)address, symbolsName(symbols, symbol),
               (unsigned long long)(address - symbol->address), (unsigned long long)symbol->size);
}

void panicWriteCallTrace(struct Log *log, int level, const uintptr_t *returnAddresses, size_t count,
                         const struct SymbolTable *symbols) {
    logWriteTo(log, level, count == 0 ? "Call trace: none found" : "Call trace:");
    for (size_t frame = 0; frame < count; frame++) {
        writeFrame(log, level, frame, returnAddresses[frame], symbols);
    }
}

void panicReport(struct Log *log, const struct PanicReport *report) {
    logPanicMode(log);
    logWriteTo(log, LOG_EMERG, "Kernel panic - not syncing: %s", report->message);
    uint64_t catFrom = log->buffer.nextSequence;
    for (size_t line = 0; line < sizeof(CAT) / sizeof(CAT[0]); line++) {
        logWriteTo(log, LOG_EMERG, "%s", CAT[line]);
    }
    uint64_t catTo = log->buffer.nextSequence;
    panicWriteCallTrace(log, LOG_EMERG, report->returnAddresses, report->frameCount, report->symbols);
    if (report->others != nullptr) {
        report->others(log);
    }
    if (report->coresStoppedByNmi) {
        logWriteTo(log, LOG_EMERG, "Shutting down cpus with NMI");
    }
    // Linux's dump_kernel_offset, whose "disabled" we never print: a slide of 0 may be Limine's draw.
    logWriteTo(log, LOG_EMERG, "Kernel Offset: 0x%llx from 0x%llx (relocation range: 0x%llx-0x%llx)",
               (unsigned long long)report->kernelOffset, (unsigned long long)KERNEL_VIRTUAL_BASE,
               (unsigned long long)KERNEL_VIRTUAL_BASE, (unsigned long long)UINT64_MAX);
    if (report->screen != nullptr) {
        panicScreenShow(report->screen, log, report->message, catFrom, catTo);
    }
    logWriteTo(log, LOG_EMERG, "---[ end Kernel panic - not syncing: %s ]---", report->message);
}

enum PanicClaim panicClaim(int *owner, unsigned core) {
    int none = -1;
    if (__atomic_compare_exchange_n(owner, &none, (int)core, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        return PANIC_FIRST;
    }
    return none == (int)core ? PANIC_AGAIN : PANIC_ELSEWHERE;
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

size_t panicWalk(uintptr_t framePointer, uintptr_t *returnAddresses) {
    uintptr_t top = settings.stackTopOf != nullptr ? settings.stackTopOf(framePointer) : settings.stackTop;
    struct FrameBounds bounds = {
        .low = framePointer,
        .high = top,
        .codeStart = settings.codeStart,
        .codeEnd = settings.codeEnd,
    };
    return framesWalk(framePointer, &bounds, returnAddresses, PANIC_FRAMES_MAX);
}

// After the call stack: the other cores' backtraces, when panic_sys_info asked for them, then whatever their NMIs
// left; Linux prints both before its stop, whose NMI line follows.
static bool backtraced;

static void reportOthers(struct Log *log) {
    if (backtraced) {
        settings.reportBacktraces(log);
    }
    deferredLogFlushOthers(log, (unsigned)panicCore);
}

[[noreturn]] static void panicList(uintptr_t framePointer, const char *format, va_list arguments) {
    cpuInterruptsOff();
    // Linux's panic_smp_self_stop: halted, interrupts off, where the panicking core's NMI stops it for good.
    if (panicClaim(&panicCore, thisCoreNumber()) == PANIC_ELSEWHERE) {
        cpuHaltForever();
    }
    depth++;
    if (depth > 1) {
        panicAgain(format);
    }
    // Before any line, as no core may write the log or a console under the panic once its locks are freed; Linux's
    // order (its lines wait in a lockless ring until the consoles are flushed, after the stop). The backtraces too,
    // into the other cores' deferred logs, as they need the cores running.
    backtraced = (sysInfo & PANIC_SYS_INFO_ALL_BT) != 0 && settings.backtraceOthers != nullptr &&
                 settings.reportBacktraces != nullptr;
    if (backtraced) {
        settings.backtraceOthers();
    }
    bool coresStoppedByNmi = settings.stopOtherCores != nullptr && settings.stopOtherCores();
    formatTextList(message, sizeof(message), format, arguments);
    logPanicMode(&kernelLog);
    // This core's own NMIs' lines first, as they came before the panic; the others' after the call stack.
    deferredLogFlushCore(&kernelLog, (unsigned)panicCore);
    uintptr_t returnAddresses[PANIC_FRAMES_MAX];
    size_t frameCount = panicWalk(framePointer, returnAddresses);
    panicReport(&kernelLog, &(struct PanicReport){
                                .message = message,
                                .returnAddresses = returnAddresses,
                                .frameCount = frameCount,
                                .symbols = settings.symbols,
                                .screen = settings.screen,
                                .coresStoppedByNmi = coresStoppedByNmi,
                                .others = reportOthers,
                                .kernelOffset = settings.codeStart - KERNEL_VIRTUAL_BASE,
                            });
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
