// NMI backtraces of every core, as Linux's nmi_trigger_cpumask_backtrace and nmi_cpu_backtrace (lib/nmi_backtrace.c;
// docs/research/NMI_CORES.md): what each core is doing, even one stuck with interrupts off. The requester takes its
// own trace directly and sends an NMI to the rest; each writes its trace into its own deferred log (log/deferred.h),
// as an NMI may not write the kernel's log, and the requester copies what their own cores have not. Split in two
// for a panic, which sends before it stops the cores and reports after its call trace. Pure: the sends, clock and
// register dumps come through ops, so the tests run it; the kernel's glue is smp/kernel_backtrace.c. Cost: nothing
// until a backtrace is asked for; two bits a core.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "arch/idt.h"
#include "lib/symbols.h"
#include "log/deferred.h"
#include "log/log.h"

// Linux's NMI_BT_TIMEOUT_SEC: how long the requester waits for every core's trace.
static constexpr uint64_t SMP_BACKTRACE_WAIT_NS = 10'000'000'000;

struct SmpBacktraceOps {
    // An NMI to the core apicId.
    void (*sendNmi)(uint32_t apicId);
    uint64_t (*now)(void);
    // Linux's cpu_in_idle (arch/idle.h).
    bool (*inIdle)(uintptr_t rip);
    // Linux's show_regs onto log for an NMI's frame; its dump_stack, the caller's own trace, for frame nullptr.
    void (*show)(struct Log *log, const struct InterruptFrame *frame);
    // The kernel's symbols, naming where an idle core idles; nullptr for none.
    const struct SymbolTable *(*symbols)(void);
};

struct SmpBacktrace {
    const struct SmpBacktraceOps *ops;
    // possible bits each: the cores online (smp/stop.h's), those yet to answer (Linux's backtrace_mask), and those
    // sent the NMI, for the line naming them.
    const uint64_t *online;
    uint64_t *pending;
    uint64_t *asked;
    const uint32_t *apicIds;
    unsigned possible;
    // Linux's backtrace_flag: a backtrace runs, from send to report.
    bool busy;
    // Linux's nmi_backtrace.backtrace_idle: idle cores traced too.
    bool idle;
    // The requester, and whether the line naming the cores is written yet.
    unsigned from;
    bool announced;
};

// The requester's half, from core self, as Linux's trigger up to its wait: every online core but exclude (-1 for
// none, Linux's exclude_cpu) asked, up to SMP_BACKTRACE_WAIT_NS for them all to answer. With log, self's own trace and
// the line naming the others are written there at once, as Linux's; without (a panic, excluding itself), the line
// waits for the report. false, nothing done, while another backtrace runs.
bool smpBacktraceSend(struct SmpBacktrace *backtrace, unsigned self, int exclude, struct Log *log);

// The rest, onto log: the line naming the cores if not yet written, every other core's deferred lines copied (Linux's
// printk_trigger_flush), Linux's line naming any that never answered; then the next backtrace may run.
void smpBacktraceReport(struct SmpBacktrace *backtrace, struct Log *log);

// Linux's nmi_cpu_backtrace, an NMI_LOCAL handler's work on core: when asked, its trace onto its deferred log as one
// batch (or where it idles), and it answers. false for an NMI that is not the backtrace's.
bool smpBacktraceTake(struct SmpBacktrace *backtrace, unsigned core, const struct InterruptFrame *frame,
                      struct DeferredLog *log);
