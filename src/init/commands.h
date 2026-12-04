// Commands typed into the running kernel over COM1 (docs/architecture/commands.md), as GameEngine's --send and close
// to Linux's magic SysRq on a serial line: a line at a time, each run from the port's interrupt (lib/commands.h).
// Off unless serial_commands is set: on a real machine the port is a way in. Cost: nothing until a byte comes, then
// one interrupt for up to 8 bytes.
#pragma once

#include "init/memory.h"
#include "log/serial.h"
#include "settings/settings.h"

#include <stddef.h>

extern const struct SettingsTable commandSettings;

// What the commands reach.
struct CommandsSetup {
    struct SerialPort *port;
    // Every setting, for `settings`.
    const struct SettingsTable *tables;
    size_t tableCount;
    struct KernelMemory *memory;
    // `quit` ends QEMU only under test-exit; elsewhere it is refused.
    bool exitsQemu;
};

// With serial_commands, once the IOAPIC lines run: COM1's line taken and its received-data interrupt on, logged.
// Whether the kernel listens: not without the setting, a working port or a line.
bool commandsStart(const struct CommandsSetup *setup);
