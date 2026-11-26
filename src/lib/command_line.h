// The kernel's command line read as Linux reads it (lib/cmdline.c next_arg, kernel/params.c;
// docs/research/SETTINGS.md): words split at white space outside double quotes, each a name and perhaps a value after
// its first '='.
#pragma once

#include <stddef.h>

// Linux's limit on x86 (COMMAND_LINE_SIZE, arch/x86/include/asm/setup.h), the end byte included.
static constexpr size_t COMMAND_LINE_SIZE = 2048;

// A word, pointing into the line: the name, and the value after the first '=' (nullptr when there is none; "a=" has
// an empty one). Quotes are taken off the value's ends, and off the word's when it starts with one.
struct CommandLineWord {
    const char *name;
    size_t nameLength;
    const char *value;
    size_t valueLength;
};

// Reads the word at *line and moves *line past it and the white space after. False at the line's end (the word's name
// then nullptr), or at a bare "--", which ends the kernel's words: *line is then what follows, init's arguments.
bool commandLineNext(const char **line, struct CommandLineWord *word);

// Whether the word's name is name, a dash and an underscore counting as the same (Linux's parameqn).
bool commandLineNameIs(const struct CommandLineWord *word, const char *name);

// Whether word is one of the line's words, whole and without a value; a missing line (nullptr) has none.
bool commandLineHas(const char *commandLine, const char *word);
