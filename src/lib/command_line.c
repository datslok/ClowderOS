#include "lib/command_line.h"

static bool isSpace(char character) {
    return character == ' ' || character == '\t' || character == '\n';
}

bool commandLineHas(const char *commandLine, const char *word) {
    if (commandLine == nullptr) {
        return false;
    }
    const char *at = commandLine;
    while (*at != '\0') {
        while (isSpace(*at)) {
            at++;
        }
        const char *letter = word;
        while (*letter != '\0' && *at == *letter) {
            at++;
            letter++;
        }
        if (*letter == '\0' && (*at == '\0' || isSpace(*at))) {
            return true;
        }
        while (*at != '\0' && !isSpace(*at)) {
            at++;
        }
    }
    return false;
}
