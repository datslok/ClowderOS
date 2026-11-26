#include "lib/command_line.h"

// C's isspace, as Linux's.
static bool isSpace(char character) {
    return character == ' ' || (character >= '\t' && character <= '\r');
}

static const char *skipSpaces(const char *at) {
    while (isSpace(*at)) {
        at++;
    }
    return at;
}

// Linux's next_arg without writing into the line: a leading quote is skipped and opens a quoted word; any quote
// toggles whether white space ends the word; the first '=' after the word's first character splits it; a quote is
// cut from the end of a value that starts with one, and of a word that does.
static void readWord(const char *start, struct CommandLineWord *word, const char **end) {
    bool quoted = *start == '"';
    const char *text = quoted ? start + 1 : start;
    bool inQuote = quoted;
    size_t equals = 0;
    size_t length = 0;
    for (; text[length] != '\0'; length++) {
        if (isSpace(text[length]) && !inQuote) {
            break;
        }
        if (equals == 0 && text[length] == '=') {
            equals = length;
        }
        if (text[length] == '"') {
            inQuote = !inQuote;
        }
    }
    *end = text + length;
    bool closingQuote = length > 0 && text[length - 1] == '"';
    word->name = text;
    if (equals == 0) {
        word->nameLength = quoted && closingQuote ? length - 1 : length;
        word->value = nullptr;
        word->valueLength = 0;
        return;
    }
    word->nameLength = equals;
    size_t valueStart = equals + 1;
    bool valueQuoted = text[valueStart] == '"';
    if (valueQuoted) {
        valueStart++;
    }
    size_t valueEnd = (quoted || valueQuoted) && closingQuote ? length - 1 : length;
    word->value = text + valueStart;
    word->valueLength = valueEnd > valueStart ? valueEnd - valueStart : 0;
}

bool commandLineNext(const char **line, struct CommandLineWord *word) {
    const char *at = skipSpaces(*line);
    if (*at == '\0') {
        *line = at;
        *word = (struct CommandLineWord){};
        return false;
    }
    const char *end;
    readWord(at, word, &end);
    *line = skipSpaces(end);
    return !(word->value == nullptr && word->nameLength == 2 && word->name[0] == '-' && word->name[1] == '-');
}

static char underscored(char character) {
    return character == '-' ? '_' : character;
}

bool commandLineNameIs(const struct CommandLineWord *word, const char *name) {
    size_t index = 0;
    for (; index < word->nameLength; index++) {
        if (name[index] == '\0' || underscored(word->name[index]) != underscored(name[index])) {
            return false;
        }
    }
    return name[index] == '\0';
}

bool commandLineHas(const char *commandLine, const char *word) {
    if (commandLine == nullptr) {
        return false;
    }
    struct CommandLineWord found;
    const char *at = commandLine;
    while (commandLineNext(&at, &found)) {
        if (found.value == nullptr && commandLineNameIs(&found, word)) {
            return true;
        }
    }
    return false;
}
