// Commands typed into a running kernel, a line at a time (docs/architecture/commands.md): the line built a byte at a
// time from the serial port, then its first word looked up in a table and the command run with the rest. Untrusted
// input (CLAUDE.md rule 13): only printable ASCII, a bounded line, a known name, arguments only where a command takes
// them. Pure: the bytes and the table are the caller's, so tests feed their own.
#pragma once

#include <stddef.h>
#include <stdint.h>

// A terminal's width: every command and its arguments fit.
static constexpr size_t COMMAND_LINE_MAX = 80;

enum CommandLineState : uint8_t {
    COMMAND_LINE_GOOD,
    // A byte not printable ASCII, or one the chip received bad: the line is refused at its end.
    COMMAND_LINE_NOT_TEXT,
    // Past COMMAND_LINE_MAX bytes: the rest dropped, the line refused at its end, never cut short and run.
    COMMAND_LINE_TOO_LONG,
};

struct CommandLine {
    char text[COMMAND_LINE_MAX + 1];
    size_t length;
    enum CommandLineState state;
};

// Takes one byte: printable ASCII is added, backspace or DEL takes the last back, CR or LF ends the line. True when
// a line ended that holds more than spaces, to run with commandRun, then clear; a blank line is cleared at once, so
// the LF of a CR LF ends nothing.
bool commandLineTake(struct CommandLine *line, uint8_t byte);

// The line refused at its end: the chip received a byte bad (log/serial.h's SERIAL_BAD).
void commandLineSpoil(struct CommandLine *line);

void commandLineClear(struct CommandLine *line);

struct Command {
    const char *name;
    // What it takes, for help ("[name]"); nullptr when it takes nothing, and then arguments are refused.
    const char *arguments;
    const char *help;
    // Runs with the line's text after the name and its spaces, "" when there is none.
    void (*run)(const char *arguments);
};

// Runs the command the line's first word names. 0; -EILSEQ for a line with a byte not text, -ENAMETOOLONG for an
// overlong one, -ENOENT when no command has the name, -E2BIG for arguments to a command taking none.
int commandRun(const struct CommandLine *line, const struct Command *commands, size_t count);
