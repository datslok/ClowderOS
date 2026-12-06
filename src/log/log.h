// The kernel's log: Linux's eight levels, every line kept in a ring with its level and time, printed on each console
// whose level lets it through (docs/research/LOGGING.md). A file names its lines' prefix by defining LOG_PREFIX
// before including this, as Linux's pr_fmt: #define LOG_PREFIX "boot: ".
#pragma once

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#include "arch/spinlock.h"
#include "lib/ratelimit.h"
#include "log/buffer.h"
#include "settings/settings.h"

// Linux's levels, with its numbers (include/linux/kern_levels.h).
enum LogLevel {
    LOG_EMERG = 0,
    LOG_ALERT = 1,
    LOG_CRIT = 2,
    LOG_ERR = 3,
    LOG_WARNING = 4,
    LOG_NOTICE = 5,
    LOG_INFO = 6,
    LOG_DEBUG = 7,
};

// A line prints when its level is below the console level; Linux's default, quiet and debug values.
static constexpr int LOG_CONSOLE_LEVEL_DEFAULT = 7;
static constexpr int LOG_CONSOLE_LEVEL_QUIET = 4;
static constexpr int LOG_CONSOLE_LEVEL_DEBUG = 10;
// Above every level: Linux's CONSOLE_LOGLEVEL_MOTORMOUTH, which a panic sets.
static constexpr int LOG_CONSOLE_LEVEL_EVERYTHING = 15;

// The kernel log's ring: Linux's default is 128 KiB, FreeBSD's 96, Haiku's 64; 64 KiB holds a boot of ~1000 lines.
static constexpr size_t LOG_BUFFER_SIZE = 64 * 1024;

// Where lines go: the serial port, the screen. A console plugs in with its write function.
struct LogConsole {
    void (*write)(void *context, const char *text, size_t length);
    // Optional: told each line's level just before the line, so a console can colour by level.
    void (*level)(void *context, int level);
    // Optional: told when the log has sent all it had, so a console that batches (the screen) draws once.
    void (*flush)(void *context);
    void *context;
    // The log's own: this console's place in the ring and the next console.
    struct LogCursor cursor;
    struct LogConsole *next;
};

// Many cores log at once (docs/research/LOGGING.md): the ring is under a short lock taken with interrupts off, held
// to copy one record in or out; the consoles are printed by one core at a time, the one that set printing, as Linux's
// console lock. A core finding another printing leaves its line in the ring and goes on: the printing core prints it
// before it lets go. So no core waits on a slow console but the one printing, and lines never interleave.
struct Log {
    struct LogBuffer buffer;
    struct SpinLock bufferLock;
    struct LogConsole *consoles;
    // The time since boot; none until the clock starts (time/kernel_clock.h), so lines show 0, as Linux's first do.
    uint64_t (*clock_ns)(void);
    int consoleLevel;
    // Linux's ignore_loglevel: every line prints, whatever the console level.
    bool ignoreLevel;
    bool printing;
};

// The kernel's log, ready before any code runs: lines logged before a console exists wait in its ring.
extern struct Log kernelLog;

// The log's settings, Linux's: loglevel=, quiet, debug, ignore_loglevel.
extern const struct SettingsTable logSettings;

// Adds a console; it is sent every line still in the ring at once, then each new one.
// Both wait while another core prints; never from a console's own functions.
void logAddConsole(struct Log *log, struct LogConsole *console);
void logRemoveConsole(struct Log *log, struct LogConsole *console);

// Formats a line (lib/format.h), cut at LOG_LINE_MAX - 1 bytes, one trailing newline dropped, keeps it and prints
// it. A level outside the eight is a warning, as Linux's default for a line without one.
[[gnu::format(printf, 3, 0)]] void logWriteListTo(struct Log *log, int level, const char *format, va_list arguments);
[[gnu::format(printf, 3, 4)]] void logWriteTo(struct Log *log, int level, const char *format, ...);
[[gnu::format(printf, 2, 3)]] void logWrite(int level, const char *format, ...);

// Linux's printk_ratelimited: the line only when limit allows it at now_ns, after the count held back, under function's
// name ("%s: %u callbacks suppressed", a warning).
[[gnu::format(printf, 6, 7)]] void logWriteLimitedTo(struct Log *log, struct RateLimit *limit, uint64_t now_ns,
                                                     const char *function, int level, const char *format, ...);

// Keeps and prints a line already formatted, with the time it was written at: a deferred line's (log/deferred.h).
void logWriteRecord(struct Log *log, int level, uint64_t time_ns, const char *text, size_t length);

// A program's bytes to every console, as they are and not kept (a tty's output is not in Linux's dmesg), in the
// default colour. They take the consoles as a line does: lines waiting print first, lines logged meanwhile after,
// so neither splits the other. Waits while another core prints; never from a console's own functions.
void logWriteText(struct Log *log, const char *text, size_t length);

// Text straight to every console: not formatted, not kept. For when the log itself may be what broke.
void logWriteRaw(struct Log *log, const char *text, size_t length);

// Prints every line the ring holds on console, whatever its level, except those numbered skipFrom up to skipTo, then
// tells it the pass ended; console need not be the log's. For the panic screen, which shows the newest of them.
void logReplay(const struct Log *log, struct LogConsole *console, uint64_t skipFrom, uint64_t skipTo);

// Returns once every line logged so far is printed: waits for a core printing to let go, then prints what is left,
// as Linux's pr_flush. Before the kernel ends QEMU, so lines left to another core are not lost; never from a
// console's own functions.
void logSync(struct Log *log);

// From a panic on, as Linux's console_verbose and console_flush_on_panic: every line prints (unless the console level
// is 0, silent), even if a console was cut off mid-line.
void logPanicMode(struct Log *log);

#ifndef LOG_PREFIX
#define LOG_PREFIX ""
#endif

#define logEmergency(format, ...) logWrite(LOG_EMERG, LOG_PREFIX format __VA_OPT__(, ) __VA_ARGS__)
#define logAlert(format, ...) logWrite(LOG_ALERT, LOG_PREFIX format __VA_OPT__(, ) __VA_ARGS__)
#define logCritical(format, ...) logWrite(LOG_CRIT, LOG_PREFIX format __VA_OPT__(, ) __VA_ARGS__)
#define logError(format, ...) logWrite(LOG_ERR, LOG_PREFIX format __VA_OPT__(, ) __VA_ARGS__)
#define logWarning(format, ...) logWrite(LOG_WARNING, LOG_PREFIX format __VA_OPT__(, ) __VA_ARGS__)
#define logNotice(format, ...) logWrite(LOG_NOTICE, LOG_PREFIX format __VA_OPT__(, ) __VA_ARGS__)
#define logInfo(format, ...) logWrite(LOG_INFO, LOG_PREFIX format __VA_OPT__(, ) __VA_ARGS__)
#define logDebug(format, ...) logWrite(LOG_DEBUG, LOG_PREFIX format __VA_OPT__(, ) __VA_ARGS__)
