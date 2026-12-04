// The kernel's panic: it stops, saying why and how it got there, in Linux's order (docs/research/LOGGING.md). A cat
// pushes the kernel off a table between the message and the call stack.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "lib/symbols.h"
#include "log/log.h"
#include "log/panic_screen.h"

// The most frames a call stack prints.
static constexpr size_t PANIC_FRAMES_MAX = 32;

struct PanicSetup {
    // The kernel's code: a return address outside it ends the call stack. Its start less KERNEL_VIRTUAL_BASE is the
    // loader's slide, printed by a panic.
    uintptr_t codeStart;
    uintptr_t codeEnd;
    // The boot stack's top for the walk: kernelMain's frame, whose words are the loader's, so they are never read.
    uintptr_t stackTop;
    // The screen the panic takes over, once the screen console runs; none before.
    const struct PanicScreen *screen;
    // The kernel's symbols, naming the call stack's addresses, once the hand-over is read; none before.
    const struct SymbolTable *symbols;
    // The boot tests' switch: a panic ends QEMU with QEMU_EXIT_PANICKED (arch/qemu.h).
    bool exitsQemu;
    // Stops every other core, once they run (smp/kernel_stop.h); true when some needed an NMI. None before.
    bool (*stopOtherCores)(void);
    // panic_sys_info's all_bt, once the other cores run (smp/kernel_backtrace.h): before the stop, an NMI backtrace
    // of every other core into its deferred log; after the call trace, Linux's lines around them, the lines copied.
    void (*backtraceOthers)(void);
    void (*reportBacktraces)(struct Log *log);
    // The top of this core's stack holding a frame pointer, 0 for none (irq/exceptions.h): the walk's bound, so a
    // panic on any core walks its own stack. Before it is set, stackTop.
    uintptr_t (*stackTopOf)(uintptr_t framePointer);
};

// Called by kernelMain first, again with the symbols, again with the screen and the QEMU switch, and once the other
// cores run.
void panicSetup(const struct PanicSetup *setup);

struct PanicReport {
    const char *message;
    // The call stack's return addresses, nearest first, named from symbols when there are any.
    const uintptr_t *returnAddresses;
    size_t frameCount;
    const struct SymbolTable *symbols;
    const struct PanicScreen *screen;
    // Some other core was stopped by an NMI (smp/stop.h).
    bool coresStoppedByNmi;
    // Writes the other cores' lines after the call stack: their NMI backtraces, what their NMIs left. Optional.
    void (*others)(struct Log *log);
    // How far the loader slid the kernel from KERNEL_VIRTUAL_BASE: a raw address less it is build/whisker.elf's.
    uint64_t kernelOffset;
};

// What a panic prints on log, every line an emergency: "Kernel panic - not syncing: <message>", the cat, the call
// stack, each frame named as Linux's %pB ("runPanicTests+0x23/0x60"), the other cores' lines, Linux's "Shutting down
// cpus with NMI" when it
// took one, Linux's "Kernel Offset: ...", "---[ end Kernel panic - not syncing: <message> ]---". Every line prints from
// here on (logPanicMode). With a screen, the panic screen is drawn before the end line, as Linux's drm_panic, without
// the ASCII cat: the picture stands for it.
void panicReport(struct Log *log, const struct PanicReport *report);

// Who panics, as Linux's panic_cpu: owner holds the first core to panic, -1 before.
enum PanicClaim {
    // core is the first: it goes on.
    PANIC_FIRST,
    // core panicked already: a panic inside its panic.
    PANIC_AGAIN,
    // Another core is panicking: core stops, as Linux's panic_smp_self_stop.
    PANIC_ELSEWHERE,
};
enum PanicClaim panicClaim(int *owner, unsigned core);

// Interrupts off, the report on the kernel's log with the caller's call stack, then the core halts for good. A panic
// inside the panic writes its format unformatted straight to the consoles, once, and halts.
[[noreturn]] [[gnu::format(printf, 1, 2)]] void panic(const char *format, ...);

// The same, the call stack walked from framePointer: a fault's, so it starts at the faulting function's caller rather
// than in the handler.
[[noreturn]] [[gnu::format(printf, 2, 3)]] void panicFrom(uintptr_t framePointer, const char *format, ...);

// What panicSetup was last given: the code's bounds and the symbols, which a fault's report uses too.
const struct PanicSetup *panicCurrentSetup(void);

// The call stack from framePointer, up to PANIC_FRAMES_MAX return addresses, bounded by the stack holding it.
size_t panicWalk(uintptr_t framePointer, uintptr_t *returnAddresses);

// "Call trace:" and each return address named as Linux's %pB, or "Call trace: none found": the panic's, and an NMI
// backtrace's (Linux's show_regs).
void panicWriteCallTrace(struct Log *log, int level, const uintptr_t *returnAddresses, size_t count,
                         const struct SymbolTable *symbols);

// The panicking core, Linux's panic_cpu; -1 when none panics.
int panicCoreNow(void);

// Linux's SYS_INFO bits (include/linux/sys_info.h); only all_bt acts yet, as the others need tasks, timers, locks
// and tracing not built.
static constexpr uint64_t PANIC_SYS_INFO_ALL_BT = 0x40;

// panic_sys_info= and Linux's deprecated panic_print= (also as sysctl.kernel.*): what a panic shows beside its own.
extern const struct SettingsTable panicInfoSettings;
uint64_t panicSysInfo(void);
