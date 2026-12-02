#include "log/log.h"

#include "lib/format.h"

#include <limits.h>

static constexpr uint64_t NS_PER_SECOND = 1000000000;
static constexpr uint64_t NS_PER_MICROSECOND = 1000;

// No lock yet: one core. With more, one spinlock with interrupts off around the ring and the consoles, never taken
// by a panic (docs/research/LOGGING.md).
static char kernelLogStorage[LOG_BUFFER_SIZE];
struct Log kernelLog = {
    .buffer = {.storage = kernelLogStorage, .size = sizeof(kernelLogStorage)},
    .consoleLevel = LOG_CONSOLE_LEVEL_DEFAULT,
};

// Linux's (Documentation/admin-guide/kernel-parameters.txt). loglevel= takes any number, as its get_option does, but
// not "7abc", which get_option reads as 7. Linux's early ignore_loglevel sets it whatever the value and
// printk.ignore_loglevel= takes a boolean: here the one name, a boolean.
static const struct Setting LOG_SETTINGS[] = {
    {.name = "loglevel",
     .type = SETTING_INTEGER,
     .variable = &kernelLog.consoleLevel,
     .minimum = INT_MIN,
     .maximum = INT_MAX},
    {.name = "quiet", .type = SETTING_PRESET, .variable = &kernelLog.consoleLevel, .preset = LOG_CONSOLE_LEVEL_QUIET},
    {.name = "debug", .type = SETTING_PRESET, .variable = &kernelLog.consoleLevel, .preset = LOG_CONSOLE_LEVEL_DEBUG},
    {.name = "ignore_loglevel", .type = SETTING_BOOL, .variable = &kernelLog.ignoreLevel},
};
const struct SettingsTable logSettings = SETTINGS_TABLE(LOG_SETTINGS);

static void put(struct LogConsole *console, const char *text, size_t length) {
    console->write(console->context, text, length);
}

static void tellLevel(struct LogConsole *console, int level) {
    if (console->level != nullptr) {
        console->level(console->context, level);
    }
}

static void tellFlush(struct LogConsole *console) {
    if (console->flush != nullptr) {
        console->flush(console->context);
    }
}

// Linux's prefix, seconds and microseconds since boot: "[    1.000250] ".
static void printRecord(struct LogConsole *console, const struct LogRecord *record) {
    tellLevel(console, record->level);
    char prefix[32];
    size_t length =
        formatText(prefix, sizeof(prefix), "[%5llu.%06llu] ", (unsigned long long)(record->time_ns / NS_PER_SECOND),
                   (unsigned long long)(record->time_ns % NS_PER_SECOND / NS_PER_MICROSECOND));
    put(console, prefix, length);
    put(console, record->text, record->length);
    put(console, "\n", 1);
}

// As Linux's "** N printk messages dropped **": a console that fell behind says what it missed.
static void printDropped(struct LogConsole *console, uint64_t dropped) {
    char line[64];
    size_t length = formatText(line, sizeof(line), "** %llu log lines dropped **\n", (unsigned long long)dropped);
    tellLevel(console, LOG_WARNING);
    put(console, line, length);
}

// The level is applied here, not when the line is kept, so a console added with a higher level sees the lines
// hidden from the others.
static void flushConsole(struct Log *log, struct LogConsole *console) {
    struct LogRecord record;
    uint64_t dropped = 0;
    bool printed = false;
    while (logBufferRead(&log->buffer, &console->cursor, &record, &dropped)) {
        if (dropped != 0) {
            printDropped(console, dropped);
            dropped = 0;
            printed = true;
        }
        if (record.level < log->consoleLevel || log->ignoreLevel) {
            printRecord(console, &record);
            printed = true;
        }
    }
    if (printed) {
        tellFlush(console);
    }
}

// A console that logs while printing does not recurse: its line is kept, and the pass repeats until no line was
// added, so every console gets it.
static void flush(struct Log *log) {
    if (log->flushing) {
        return;
    }
    log->flushing = true;
    uint64_t seen;
    do {
        seen = log->buffer.nextSequence;
        for (struct LogConsole *console = log->consoles; console != nullptr; console = console->next) {
            flushConsole(log, console);
        }
    } while (seen != log->buffer.nextSequence);
    log->flushing = false;
}

void logRemoveConsole(struct Log *log, struct LogConsole *console) {
    for (struct LogConsole **link = &log->consoles; *link != nullptr; link = &(*link)->next) {
        if (*link == console) {
            *link = console->next;
            return;
        }
    }
}

// Consoles print in the order they were added; adding one twice moves it to the end and replays it.
void logAddConsole(struct Log *log, struct LogConsole *console) {
    logRemoveConsole(log, console);
    console->cursor = logBufferOldest(&log->buffer);
    console->next = nullptr;
    struct LogConsole **link = &log->consoles;
    while (*link != nullptr) {
        link = &(*link)->next;
    }
    *link = console;
    flush(log);
}

void logWriteListTo(struct Log *log, int level, const char *format, va_list arguments) {
    char text[LOG_LINE_MAX];
    size_t length = formatTextList(text, sizeof(text), format, arguments);
    if (length > sizeof(text) - 1) {
        length = sizeof(text) - 1;
    }
    if (length > 0 && text[length - 1] == '\n') {
        length--;
    }
    logWriteRecord(log, level, log->clock_ns != nullptr ? log->clock_ns() : 0, text, length);
}

void logWriteRecord(struct Log *log, int level, uint64_t time_ns, const char *text, size_t length) {
    if (level < LOG_EMERG || level > LOG_DEBUG) {
        level = LOG_WARNING;
    }
    logBufferAppend(&log->buffer, (uint8_t)level, time_ns, text, length);
    flush(log);
}

void logWriteTo(struct Log *log, int level, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    logWriteListTo(log, level, format, arguments);
    va_end(arguments);
}

void logWriteLimitedTo(struct Log *log, struct RateLimit *limit, uint64_t now_ns, const char *function, int level,
                       const char *format, ...) {
    unsigned suppressed = 0;
    if (!rateLimitAllows(limit, now_ns, &suppressed)) {
        return;
    }
    if (suppressed != 0) {
        logWriteTo(log, LOG_WARNING, "%s: %u callbacks suppressed", function, suppressed);
    }
    va_list arguments;
    va_start(arguments, format);
    logWriteListTo(log, level, format, arguments);
    va_end(arguments);
}

void logWrite(int level, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    logWriteListTo(&kernelLog, level, format, arguments);
    va_end(arguments);
}

void logWriteRaw(struct Log *log, const char *text, size_t length) {
    for (struct LogConsole *console = log->consoles; console != nullptr; console = console->next) {
        put(console, text, length);
        tellFlush(console);
    }
}

// The record static, as panic's buffers: the stack may be nearly full when a panic comes.
void logReplay(const struct Log *log, struct LogConsole *console, uint64_t skipFrom, uint64_t skipTo) {
    static struct LogRecord record;
    struct LogCursor cursor = logBufferOldest(&log->buffer);
    uint64_t dropped = 0;
    while (logBufferRead(&log->buffer, &cursor, &record, &dropped)) {
        if (record.sequence < skipFrom || record.sequence >= skipTo) {
            printRecord(console, &record);
        }
    }
    tellFlush(console);
}

void logPanicMode(struct Log *log) {
    if (log->consoleLevel != 0) {
        log->consoleLevel = LOG_CONSOLE_LEVEL_EVERYTHING;
    }
    log->flushing = false;
}
