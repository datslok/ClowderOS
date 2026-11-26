// The kernel's panic: it stops, saying why and how it got there, in Linux's order (docs/research/LOGGING.md). A cat
// pushes the kernel off a table between the message and the call stack.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "log/log.h"
#include "log/panic_screen.h"

// The most frames a call stack prints.
static constexpr size_t PANIC_FRAMES_MAX = 32;

struct PanicSetup {
    // The kernel's code: a return address outside it ends the call stack.
    uintptr_t codeStart;
    uintptr_t codeEnd;
    // The boot stack's top for the walk: kernelMain's frame, whose words are the loader's, so they are never read.
    uintptr_t stackTop;
    // The screen the panic takes over, once the screen console runs; none before.
    const struct PanicScreen *screen;
    // The boot tests' switch: a panic ends QEMU with QEMU_EXIT_PANICKED (arch/qemu.h).
    bool exitsQemu;
};

// Called by kernelMain first, then again once the command line is read.
void panicSetup(const struct PanicSetup *setup);

// What a panic prints on log, every line an emergency: "Kernel panic - not syncing: <message>", the cat, the call
// stack's return addresses nearest first, "---[ end Kernel panic - not syncing: <message> ]---". Every line prints
// from here on (logPanicMode). With a screen, the panic screen is drawn before the end line, as Linux's drm_panic,
// without the ASCII cat: the picture stands for it.
void panicReport(struct Log *log, const char *message, const uintptr_t *returnAddresses, size_t frameCount,
                 const struct PanicScreen *screen);

// Interrupts off, the report on the kernel's log with the caller's call stack, then the core halts for good. A panic
// inside the panic writes its format unformatted straight to the consoles, once, and halts.
[[noreturn]] [[gnu::format(printf, 1, 2)]] void panic(const char *format, ...);
