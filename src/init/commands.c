#include "init/commands.h"

#include "arch/qemu.h"
#include "irq/lines.h"
#include "lib/commands.h"
#include "lib/errno.h"
#define LOG_PREFIX "command: "
#include "log/log.h"
#include "log/panic.h"
#include "random/kernel_random.h"
#include "smp/kernel_backtrace.h"

// Linux's 8250 reads at most 256 bytes an interrupt (serial8250_rx_chars), so a flood cannot hold a core.
static constexpr unsigned READS_AN_INTERRUPT = 256;

static bool serialCommands;

static const struct Setting SETTINGS[] = {
    {.name = "serial_commands", .type = SETTING_BOOL, .variable = &serialCommands},
};

const struct SettingsTable commandSettings = SETTINGS_TABLE(SETTINGS);

static struct CommandsSetup setup;
static struct IrqLine line;
// The line being typed: one port, its interrupt on one core, so no lock.
static struct CommandLine typed;

static void runHelp(const char *arguments);

static void runSettings(const char *arguments) {
    struct CommandLineWord wanted = {.name = arguments};
    while (arguments[wanted.nameLength] != '\0' && arguments[wanted.nameLength] != ' ') {
        wanted.nameLength++;
    }
    unsigned shown = 0;
    for (size_t table = 0; table < setup.tableCount; table++) {
        for (size_t index = 0; index < setup.tables[table].count; index++) {
            const struct Setting *setting = &setup.tables[table].settings[index];
            char value[64];
            bool named = wanted.nameLength == 0 || commandLineNameIs(&wanted, setting->name);
            if (named && settingsFormat(setting, value, sizeof(value)) == 0) {
                logInfo("%s=%s", setting->name, value);
                shown++;
            }
        }
    }
    if (shown == 0) {
        logInfo("settings: no setting with a value is named %.*s", (int)wanted.nameLength, wanted.name);
    }
}

static void runMemory(const char *) {
    memoryLogStats(setup.memory);
}

static void runBacktrace(const char *) {
    if (!smpBacktraceAll()) {
        logInfo("backtrace: refused, one is already being taken");
    }
}

static void runRandom(const char *) {
    kernelRandomReseed();
    logInfo("random: reseeded, generation %llu", (unsigned long long)kernelRandomGeneration());
}

// Linux's sysrq 'c'.
static void runPanic(const char *) {
    panic("command: panic, as asked over serial");
}

static void runQuit(const char *) {
    if (!setup.exitsQemu) {
        logInfo("quit: only under test-exit, in QEMU");
        return;
    }
    logInfo("quit: QEMU ends");
    logSync(&kernelLog);
    qemuExit(QEMU_EXIT_PASSED);
}

static const struct Command COMMANDS[] = {
    {.name = "help", .help = "lists the commands", .run = runHelp},
    {.name = "settings", .arguments = "[name]", .help = "every setting's value, or one's", .run = runSettings},
    {.name = "memory", .help = "memory's use, as at boot", .run = runMemory},
    {.name = "backtrace", .help = "every core's call stack, by NMI", .run = runBacktrace},
    {.name = "random", .help = "reseeds the random numbers now", .run = runRandom},
    {.name = "panic", .help = "panics, as Linux's sysrq c", .run = runPanic},
    {.name = "quit", .help = "ends QEMU, under test-exit", .run = runQuit},
};

static constexpr size_t COMMAND_COUNT = sizeof(COMMANDS) / sizeof(COMMANDS[0]);

static void runHelp(const char *) {
    for (size_t index = 0; index < COMMAND_COUNT; index++) {
        const struct Command *command = &COMMANDS[index];
        logInfo("%s%s%s: %s", command->name, command->arguments != nullptr ? " " : "",
                command->arguments != nullptr ? command->arguments : "", command->help);
    }
}

// The line logged as typed (the port does not echo), then run; a refusal says why.
static void runTyped(void) {
    if (typed.state == COMMAND_LINE_GOOD) {
        logInfo("> %s", typed.text);
    }
    int error = commandRun(&typed, COMMANDS, COMMAND_COUNT);
    if (error == -EILSEQ) {
        logWarning("refused: a byte that is not plain text");
    } else if (error == -ENAMETOOLONG) {
        logWarning("refused: longer than %zu bytes", COMMAND_LINE_MAX);
    } else if (error == -ENOENT) {
        logWarning("unknown; help lists the commands");
    } else if (error == -E2BIG) {
        logWarning("refused: this command takes no arguments");
    }
    commandLineClear(&typed);
}

// Every byte waiting, up to Linux's bound; past it the interrupt is turned off and on, so the chip raises its line
// anew for the rest: the ISA line is edge-triggered, and one left high would never interrupt again.
static void receive(struct InterruptFrame *) {
    unsigned reads = 0;
    uint8_t byte = 0;
    enum SerialReceived received = SERIAL_NOTHING;
    while (reads < READS_AN_INTERRUPT && (received = serialRead(setup.port, &byte)) != SERIAL_NOTHING) {
        reads++;
        if (received == SERIAL_BAD) {
            commandLineSpoil(&typed);
        } else if (commandLineTake(&typed, byte)) {
            runTyped();
        }
    }
    if (reads == READS_AN_INTERRUPT) {
        serialInterruptOnReceive(setup.port, false);
        serialInterruptOnReceive(setup.port, true);
    }
    irqLineEnd(&line);
}

bool commandsStart(const struct CommandsSetup *start) {
    if (!serialCommands) {
        return false;
    }
    if (!start->port->working) {
        logWarning("serial_commands: no working COM1");
        return false;
    }
    setup = *start;
    int error = irqLineTakeIsa(SERIAL_COM1_IRQ, receive, &line);
    if (error != 0) {
        logWarning("serial_commands: COM1's IRQ %u not routed (error %d)", SERIAL_COM1_IRQ, error);
        return false;
    }
    // Bytes typed during the boot are dropped: a line half-typed then is no command.
    uint8_t byte = 0;
    while (serialRead(setup.port, &byte) != SERIAL_NOTHING) {
    }
    irqLineMask(&line, false);
    serialInterruptOnReceive(setup.port, true);
    logInfo("listening on COM1, IRQ %u on CPU#%zu; help lists the commands", SERIAL_COM1_IRQ, line.core);
    return true;
}
