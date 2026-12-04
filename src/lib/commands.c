#include "lib/commands.h"

#include "lib/errno.h"

static constexpr uint8_t BACKSPACE = 0x08;
static constexpr uint8_t DELETE = 0x7F;

static bool isBlank(const struct CommandLine *line) {
    for (size_t index = 0; index < line->length; index++) {
        if (line->text[index] != ' ') {
            return false;
        }
    }
    return true;
}

static void add(struct CommandLine *line, uint8_t byte) {
    if (line->length == COMMAND_LINE_MAX) {
        if (line->state == COMMAND_LINE_GOOD) {
            line->state = COMMAND_LINE_TOO_LONG;
        }
        return;
    }
    line->text[line->length++] = (char)byte;
    line->text[line->length] = '\0';
}

bool commandLineTake(struct CommandLine *line, uint8_t byte) {
    if (byte == '\r' || byte == '\n') {
        if (line->state == COMMAND_LINE_GOOD && isBlank(line)) {
            commandLineClear(line);
            return false;
        }
        return true;
    }
    if (byte == BACKSPACE || byte == DELETE) {
        if (line->length > 0 && line->state != COMMAND_LINE_TOO_LONG) {
            line->text[--line->length] = '\0';
        }
        return false;
    }
    if (byte < ' ' || byte > '~') {
        commandLineSpoil(line);
        return false;
    }
    add(line, byte);
    return false;
}

void commandLineSpoil(struct CommandLine *line) {
    line->state = COMMAND_LINE_NOT_TEXT;
}

void commandLineClear(struct CommandLine *line) {
    *line = (struct CommandLine){};
}

static const char *skipSpaces(const char *text) {
    while (*text == ' ') {
        text++;
    }
    return text;
}

// Whether the word of length bytes at text is name, whole.
static bool wordIs(const char *text, size_t length, const char *name) {
    size_t index = 0;
    while (index < length && name[index] != '\0' && text[index] == name[index]) {
        index++;
    }
    return index == length && name[index] == '\0';
}

int commandRun(const struct CommandLine *line, const struct Command *commands, size_t count) {
    if (line->state == COMMAND_LINE_NOT_TEXT) {
        return -EILSEQ;
    }
    if (line->state == COMMAND_LINE_TOO_LONG) {
        return -ENAMETOOLONG;
    }
    const char *word = skipSpaces(line->text);
    size_t length = 0;
    while (word[length] != '\0' && word[length] != ' ') {
        length++;
    }
    for (size_t index = 0; index < count; index++) {
        if (length == 0 || !wordIs(word, length, commands[index].name)) {
            continue;
        }
        const char *arguments = skipSpaces(word + length);
        if (*arguments != '\0' && commands[index].arguments == nullptr) {
            return -E2BIG;
        }
        commands[index].run(arguments);
        return 0;
    }
    return -ENOENT;
}
