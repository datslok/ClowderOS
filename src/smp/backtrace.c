#include "smp/backtrace.h"

#include "lib/bitmap.h"
#include "lib/format.h"

// The cores' list for Linux's two lines. Static, as one backtrace runs at a time and the stack may be a panic's.
static char coreList[LOG_LINE_MAX];

static void announce(struct SmpBacktrace *backtrace, struct Log *log) {
    backtrace->announced = true;
    if (bitmapEmpty(backtrace->asked, backtrace->possible)) {
        return;
    }
    bitmapFormatList(coreList, sizeof(coreList), backtrace->asked, backtrace->possible);
    logWriteTo(log, LOG_INFO, "Sending NMI from CPU %u to CPUs %s:", backtrace->from, coreList);
}

// Linux's nmi_cpu_backtrace(NULL): the requester's own, straight onto the log.
static void traceSelf(struct SmpBacktrace *backtrace, unsigned self, struct Log *log) {
    logWriteTo(log, LOG_WARNING, "NMI backtrace for cpu %u", self);
    backtrace->ops->show(log, nullptr);
    bitmapClear(backtrace->pending, self);
}

static void waitAnswered(const struct SmpBacktrace *backtrace) {
    uint64_t start = backtrace->ops->now();
    while (!bitmapEmpty(backtrace->pending, backtrace->possible) &&
           backtrace->ops->now() - start < SMP_BACKTRACE_WAIT_NS) {
    }
}

bool smpBacktraceSend(struct SmpBacktrace *backtrace, unsigned self, int exclude, struct Log *log) {
    if (__atomic_exchange_n(&backtrace->busy, true, __ATOMIC_ACQUIRE)) {
        return false;
    }
    backtrace->from = self;
    backtrace->announced = false;
    // Linux's cpumask_copy: a core that never answered the last one is asked afresh, or not at all.
    for (size_t word = 0; word < bitmapWords(backtrace->possible); word++) {
        backtrace->asked[word] = 0;
        __atomic_store_n(&backtrace->pending[word], 0, __ATOMIC_RELEASE);
    }
    BITMAP_FOR_EACH(core, backtrace->online, backtrace->possible) {
        if ((int)core != exclude) {
            bitmapSet(backtrace->pending, core);
        }
    }
    if (log != nullptr && bitmapTest(backtrace->pending, self)) {
        traceSelf(backtrace, self, log);
    }
    BITMAP_FOR_EACH(core, backtrace->pending, backtrace->possible) {
        bitmapSet(backtrace->asked, core);
    }
    if (log != nullptr) {
        announce(backtrace, log);
    }
    BITMAP_FOR_EACH(core, backtrace->asked, backtrace->possible) {
        backtrace->ops->sendNmi(backtrace->apicIds[core]);
    }
    waitAnswered(backtrace);
    return true;
}

void smpBacktraceReport(struct SmpBacktrace *backtrace, struct Log *log) {
    if (!backtrace->announced) {
        announce(backtrace, log);
    }
    deferredLogFlushOthers(log, backtrace->from);
    if (!bitmapEmpty(backtrace->pending, backtrace->possible)) {
        bitmapFormatList(coreList, sizeof(coreList), backtrace->pending, backtrace->possible);
        logWriteTo(log, LOG_WARNING, "After 10 seconds, these CPUS still haven't responded to the NMI: %s", coreList);
    }
    __atomic_store_n(&backtrace->busy, false, __ATOMIC_RELEASE);
}

// Linux's %pS for where it idles, or the raw address when no symbol holds it.
static void writeIdle(const struct SmpBacktrace *backtrace, unsigned core, uintptr_t rip, struct Log *log) {
    char where[SYMBOL_TEXT_MAX];
    const struct SymbolTable *symbols = backtrace->ops->symbols();
    if (!symbolsDescribe(where, sizeof(where), symbols, rip)) {
        formatText(where, sizeof(where), "0x%016llx", (unsigned long long)rip);
    }
    logWriteTo(log, LOG_WARNING, "NMI backtrace for cpu %u skipped: idling at %s", core, where);
}

// The bit cleared after the batch ends, so the requester never finds an answered core still writing.
bool smpBacktraceTake(struct SmpBacktrace *backtrace, unsigned core, const struct InterruptFrame *frame,
                      struct DeferredLog *log) {
    if (core >= backtrace->possible || !bitmapTest(backtrace->pending, core)) {
        return false;
    }
    struct Log *lines = deferredLogBegin(log);
    if (!backtrace->idle && backtrace->ops->inIdle(frame->rip)) {
        writeIdle(backtrace, core, frame->rip, lines);
    } else {
        logWriteTo(lines, LOG_WARNING, "NMI backtrace for cpu %u", core);
        backtrace->ops->show(lines, frame);
    }
    deferredLogEnd(log);
    bitmapClear(backtrace->pending, core);
    return true;
}
