// NMIs handled, not panics (docs/research/NMI_MCE.md). The entry (arch/interrupt_stubs.S, nmiEntry) is Linux's
// nested-NMI entry, so an NMI let in early by an IRET inside the handler never writes over the one running; this is
// its C side, Linux's exc_nmi and default_do_nmi: a latch, every handler of the NMI's type, then port 0x61's reason,
// then the unknown NMI, which by default is logged and survived, as Linux's. Nothing here takes a lock or writes the
// kernel's log: lines go to the core's deferred log, copied by irq work once the NMI has returned. Cost: nothing until
// an NMI comes.
#pragma once

#include <stdint.h>

#include "arch/idt.h"
#include "irq/work.h"
#include "lib/ratelimit.h"
#include "log/deferred.h"
#include "settings/settings.h"

// Linux's types (asm/nmi.h): every NMI goes to the NMI_LOCAL handlers first; NMI_SERR and NMI_IO_CHECK ones see the
// reasons port 0x61 names; NMI_UNKNOWN ones what nothing else claimed.
enum NmiType : uint8_t {
    NMI_LOCAL,
    NMI_UNKNOWN,
    NMI_SERR,
    NMI_IO_CHECK,
    NMI_TYPES,
};

// What a handler returns: Linux's NMI_DONE, or NMI_HANDLED, or how many of its sources it handled.
enum : int {
    NMI_DONE = 0,
    NMI_HANDLED = 1,
};

struct NmiAction {
    int (*handler)(enum NmiType type, struct InterruptFrame *frame);
    const char *name;
    // The longest run seen, for Linux's "took too long" line.
    uint64_t longest_ns;
    struct NmiAction *next;
};

// The handlers of each type, in the order they run. Read by NMIs without a lock: an action is filled before it is
// published, and none is ever removed yet.
struct NmiHandlers {
    struct NmiAction *heads[NMI_TYPES];
};

// The kernel's handlers.
extern struct NmiHandlers nmiHandlers;

// action runs on every NMI of type from now on, after those added before, or before them when first (Linux's
// register_nmi_handler and NMI_FLAG_FIRST). From outside an NMI; one core, so no lock yet (the SMP step's).
void nmiRegister(struct NmiHandlers *handlers, enum NmiType type, struct NmiAction *action, bool first);

// A handler running at least this long is logged when it is its longest yet: Linux's nmi_longest_ns default, 1 ms.
static constexpr uint64_t NMI_LONGEST_NS = 1'000'000;

// Linux's: unknown_nmi_panic (its boot flag and sysctl), panic_on_unrecovered_nmi, panic_on_io_nmi, all off.
extern const struct SettingsTable nmiSettings;

// Linux's nmi_state, a core's: an NMI that finds one running is latched, and the running one goes round again.
enum NmiState : uint8_t {
    NMI_NOT_RUNNING,
    NMI_EXECUTING,
    NMI_LATCHED,
};

// A core's NMI state, one in each core's per-core data (arch/per_core.h).
struct NmiCore {
    unsigned cpu;
    // An NmiState, changed by single read-modify-write instructions, as Linux's this_cpu_dec_return.
    uint8_t state;
    // Linux's back-to-back check: the last NMI's RIP, and whether it was claimed by more than one handler.
    uint64_t lastRip;
    bool swallow;
    // Linux's nmi_stats: every NMI, the unknown ones, the swallowed ones.
    uint64_t count;
    uint64_t unknown;
    uint64_t swallowed;
    const struct NmiHandlers *handlers;
    struct DeferredLog log;
    struct IrqWork flush;
    // Linux's rate limits, a core's rather than global behind a trylock: an NMI takes no lock.
    struct RateLimit uhhuh;
    struct RateLimit dazed;
    struct RateLimit tooLong;
    // Linux's show_regs onto log.
    void (*showRegisters)(struct Log *log, const struct InterruptFrame *frame);
};

// Linux's exc_nmi latch: true when this NMI is to run, false when one was running on the core, which will run once
// more.
bool nmiEnter(struct NmiCore *core);

// true while an NMI latched during the run: go round again.
bool nmiLeave(struct NmiCore *core);

// Linux's default_do_nmi for one NMI on core: nullptr to go on, else the message to panic with.
const char *nmiHandle(struct NmiCore *core, struct InterruptFrame *frame);

// The boot core's NMI state readied: before nmiEntry's gate is set (irq/exceptions.h).
void nmiStart(void);

// NMIs taken on this core so far.
uint64_t nmiCount(void);

// This core's NMI lines, for an NMI handler's own (log/deferred.h): copied after the NMI, by irq work.
struct DeferredLog *nmiThisCoreLog(void);
