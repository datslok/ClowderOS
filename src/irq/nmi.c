#include "irq/nmi.h"

#include <limits.h>

#include "arch/cpu.h"
#include "arch/io.h"
#include "arch/per_core.h"
#include "arch/preempt.h"
#include "arch/spinlock.h"
#include "irq/exceptions.h"
#include "log/panic.h"

// Port 0x61, the PC's system control port B (Linux's asm/mach_traps.h): read, bit 7 is a PCI system error (SERR),
// bit 6 an I/O channel check (IOCHK); written, bit 2 clears and turns off SERR, bit 3 clears IOCHK until written 0,
// the low four bits kept as they were.
static constexpr uint16_t NMI_REASON_PORT = 0x61;
static constexpr uint8_t NMI_REASON_SERR = 0x80;
static constexpr uint8_t NMI_REASON_IOCHK = 0x40;
static constexpr uint8_t NMI_REASON_MASK = NMI_REASON_SERR | NMI_REASON_IOCHK;
static constexpr uint8_t NMI_REASON_CLEAR_SERR = 0x04;
static constexpr uint8_t NMI_REASON_CLEAR_IOCHK = 0x08;
static constexpr uint8_t NMI_REASON_CLEAR_MASK = 0x0f;
// How long IOCHK stays cleared before it is turned back on: Linux's 20000 waits of 100 µs.
static constexpr uint64_t NMI_IO_CHECK_WAIT_NS = 2'000'000'000;

static int unknownNmiPanic;
static int panicOnUnrecoveredNmi;
static int panicOnIoNmi;

// Linux's: the unknown_nmi_panic boot flag sets 1 whatever its value; the sysctls (kernel.*) take any integer, set
// from the command line as Linux's sysctl.kernel.<name>=.
static const struct Setting NMI_SETTINGS[] = {
    {.name = "unknown_nmi_panic", .type = SETTING_PRESET, .variable = &unknownNmiPanic, .preset = 1},
    {.name = "sysctl.kernel.unknown_nmi_panic",
     .type = SETTING_INTEGER,
     .variable = &unknownNmiPanic,
     .minimum = INT_MIN,
     .maximum = INT_MAX},
    {.name = "sysctl.kernel.panic_on_unrecovered_nmi",
     .type = SETTING_INTEGER,
     .variable = &panicOnUnrecoveredNmi,
     .minimum = INT_MIN,
     .maximum = INT_MAX},
    {.name = "sysctl.kernel.panic_on_io_nmi",
     .type = SETTING_INTEGER,
     .variable = &panicOnIoNmi,
     .minimum = INT_MIN,
     .maximum = INT_MAX},
};
const struct SettingsTable nmiSettings = SETTINGS_TABLE(NMI_SETTINGS);

void nmiRegister(struct NmiHandlers *handlers, enum NmiType type, struct NmiAction *action, bool first) {
    struct NmiAction **link = &handlers->heads[type];
    while (!first && *link != nullptr) {
        link = &(*link)->next;
    }
    action->next = *link;
    __atomic_store_n(link, action, __ATOMIC_RELEASE);
}

bool nmiEnter(struct NmiCore *core) {
    if (__atomic_load_n(&core->state, __ATOMIC_RELAXED) != NMI_NOT_RUNNING) {
        __atomic_store_n(&core->state, NMI_LATCHED, __ATOMIC_RELAXED);
        return false;
    }
    __atomic_store_n(&core->state, NMI_EXECUTING, __ATOMIC_RELAXED);
    return true;
}

bool nmiLeave(struct NmiCore *core) {
    return __atomic_sub_fetch(&core->state, 1, __ATOMIC_RELAXED) != NMI_NOT_RUNNING;
}

static uint64_t now(const struct NmiCore *core) {
    uint64_t (*clock_ns)(void) = core->log.clockFrom->clock_ns;
    return clock_ns != nullptr ? clock_ns() : 0;
}

// One line onto the core's deferred log, as a batch of its own (log/deferred.h).
[[gnu::format(printf, 3, 4)]] static void writeLine(struct NmiCore *core, int level, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    logWriteListTo(deferredLogBegin(&core->log), level, format, arguments);
    va_end(arguments);
    deferredLogEnd(&core->log);
}

// A rate-limited one, Linux's printk_ratelimited.
#define writeLimited(core, limit, ...)                                                                                 \
    do {                                                                                                               \
        logWriteLimitedTo(deferredLogBegin(&(core)->log), (limit), now(core), __func__, __VA_ARGS__);                  \
        deferredLogEnd(&(core)->log);                                                                                  \
    } while (0)

// Linux's nmi_check_duration.
static void checkDuration(struct NmiCore *core, struct NmiAction *action, uint64_t duration_ns) {
    if (duration_ns < NMI_LONGEST_NS || duration_ns < action->longest_ns) {
        return;
    }
    action->longest_ns = duration_ns;
    writeLimited(core, &core->tooLong, LOG_INFO, "INFO: NMI handler (%s) took too long to run: %llu.%03u msecs",
                 action->name, (unsigned long long)(duration_ns / 1'000'000),
                 (unsigned)(duration_ns % 1'000'000 / 1000));
}

// Linux's nmi_handle: every handler, as one NMI may stand for several sources; how many they handled.
static int runHandlers(struct NmiCore *core, enum NmiType type, struct InterruptFrame *frame) {
    int handled = 0;
    for (struct NmiAction *action = __atomic_load_n(&core->handlers->heads[type], __ATOMIC_ACQUIRE); action != nullptr;
         action = __atomic_load_n(&action->next, __ATOMIC_ACQUIRE)) {
        uint64_t start = now(core);
        handled += action->handler(type, frame);
        checkDuration(core, action, now(core) - start);
    }
    return handled;
}

// Linux's pci_serr_error.
static const char *systemError(struct NmiCore *core, uint8_t reason, struct InterruptFrame *frame) {
    if (runHandlers(core, NMI_SERR, frame) > 0) {
        return nullptr;
    }
    writeLine(core, LOG_EMERG, "NMI: PCI system error (SERR) for reason %02x on CPU %u.", reason, core->cpu);
    if (panicOnUnrecoveredNmi != 0) {
        return "NMI: Not continuing";
    }
    writeLine(core, LOG_EMERG, "Dazed and confused, but trying to continue");
    portWriteByte(NMI_REASON_PORT, (reason & NMI_REASON_CLEAR_MASK) | NMI_REASON_CLEAR_SERR);
    return nullptr;
}

// Linux's io_check_error. Without a clock yet (an NMI that early), IOCHK is turned back on at once.
static const char *ioCheckError(struct NmiCore *core, uint8_t reason, struct InterruptFrame *frame) {
    if (runHandlers(core, NMI_IO_CHECK, frame) > 0) {
        return nullptr;
    }
    struct Log *lines = deferredLogBegin(&core->log);
    logWriteTo(lines, LOG_EMERG, "NMI: IOCK error (debug interrupt?) for reason %02x on CPU %u.", reason, core->cpu);
    core->showRegisters(lines, frame);
    deferredLogEnd(&core->log);
    if (panicOnIoNmi != 0) {
        return "NMI IOCK error: Not continuing";
    }
    reason = (reason & NMI_REASON_CLEAR_MASK) | NMI_REASON_CLEAR_IOCHK;
    portWriteByte(NMI_REASON_PORT, reason);
    uint64_t start = now(core);
    while (core->log.clockFrom->clock_ns != nullptr && now(core) - start < NMI_IO_CHECK_WAIT_NS) {
        cpuRelax();
    }
    portWriteByte(NMI_REASON_PORT, reason & ~NMI_REASON_CLEAR_IOCHK);
    return nullptr;
}

// Linux's unknown_nmi_error.
static const char *nmiUnknown(struct NmiCore *core, uint8_t reason, struct InterruptFrame *frame) {
    int handled = runHandlers(core, NMI_UNKNOWN, frame);
    if (handled > 0) {
        core->unknown += (uint64_t)handled;
        return nullptr;
    }
    core->unknown++;
    writeLimited(core, &core->uhhuh, LOG_EMERG, "Uhhuh. NMI received for unknown reason %02x on CPU %u.", reason,
                 core->cpu);
    if (unknownNmiPanic != 0 || panicOnUnrecoveredNmi != 0) {
        return "NMI: Not continuing";
    }
    writeLimited(core, &core->dazed, LOG_EMERG, "Dazed and confused, but trying to continue");
    return nullptr;
}

// Port 0x61 is the platform's, not a core's: one core at a time reads it and handles what it says, as Linux's
// nmi_reason_lock. Taken by trylock in a loop, as Linux's: between tries Linux runs a crash dump's callback, as the
// core holding it may be the one dumping and waiting for this core (no crash dumps here yet).
static struct SpinLock reasonLock;

static const char *handleReason(struct NmiCore *core, uint8_t reason, struct InterruptFrame *frame) {
    if ((reason & NMI_REASON_SERR) != 0) {
        return systemError(core, reason, frame);
    }
    return ioCheckError(core, reason, frame);
}

// Linux's default_do_nmi.
const char *nmiHandle(struct NmiCore *core, struct InterruptFrame *frame) {
    bool backToBack = frame->rip == core->lastRip;
    if (!backToBack) {
        core->swallow = false;
    }
    core->lastRip = frame->rip;
    int handled = runHandlers(core, NMI_LOCAL, frame);
    if (handled > 0) {
        if (handled > 1) {
            core->swallow = true;
        }
        return nullptr;
    }
    while (!spinTryLock(&reasonLock)) {
        cpuRelax();
    }
    uint8_t reason = portReadByte(NMI_REASON_PORT);
    if ((reason & NMI_REASON_MASK) != 0) {
        const char *panic = handleReason(core, reason, frame);
        spinUnlock(&reasonLock);
        return panic;
    }
    spinUnlock(&reasonLock);
    if (backToBack && core->swallow) {
        core->swallowed++;
        return nullptr;
    }
    return nmiUnknown(core, reason, frame);
}

struct NmiHandlers nmiHandlers;

// Each core's state and its lines' rings: two of 8 KiB, Linux's old per-core NMI buffer (NMI_LOG_BUF_SHIFT 13), as an
// NMI backtrace with its call trace is ~4 KiB.
struct NmiThisCore {
    struct NmiCore core;
    char log[16384];
};
PER_CORE static struct NmiThisCore thisCore;

static void flushLines(struct IrqWork *work) {
    struct NmiCore *core = work->context;
    deferredLogFlush(&core->log, &kernelLog);
}

void nmiStart(void) {
    struct NmiThisCore *mine = THIS_CORE_POINTER(thisCore);
    mine->core = (struct NmiCore){
        .cpu = thisCoreNumber(),
        .handlers = &nmiHandlers,
        .flush = {.run = flushLines, .context = &mine->core},
        .uhhuh = RATE_LIMIT_DEFAULT,
        .dazed = RATE_LIMIT_DEFAULT,
        .tooLong = RATE_LIMIT_DEFAULT,
        .showRegisters = exceptionShowRegisters,
    };
    deferredLogInit(&mine->core.log, mine->log, sizeof(mine->log), mine->core.cpu, &kernelLog);
}

struct DeferredLog *nmiThisCoreLog(void) {
    return &THIS_CORE_POINTER(thisCore)->core.log;
}

uint64_t nmiCount(void) {
    return __atomic_load_n(&THIS_CORE_POINTER(thisCore)->core.count, __ATOMIC_RELAXED);
}

// Linux's exc_nmi: CR2 kept, as the NMI may have come before a page fault's handler read it; the lines copied once it
// has returned; a panic's call stack walked from the interrupted code.
void nmiDispatch(struct InterruptFrame *frame) {
    struct NmiCore *core = &THIS_CORE_POINTER(thisCore)->core;
    if (!nmiEnter(core)) {
        return;
    }
    // Linux's __nmi_enter: an NMI and a hard interrupt, so in_interrupt holds and nothing in it switches threads.
    preemptCountAdd(NMI_OFFSET + HARDIRQ_OFFSET);
    uint64_t cr2 = cpuReadCr2();
    do {
        __atomic_add_fetch(&core->count, 1, __ATOMIC_RELAXED);
        const char *message = nmiHandle(core, frame);
        if (message != nullptr) {
            panicFrom(frame->rbp, "%s", message);
        }
        if (cpuReadCr2() != cr2) {
            cpuWriteCr2(cr2);
        }
    } while (nmiLeave(core));
    if (deferredLogPending(&core->log)) {
        irqWorkQueue(&core->flush);
    }
    preemptCountAdd(-(NMI_OFFSET + HARDIRQ_OFFSET));
}
