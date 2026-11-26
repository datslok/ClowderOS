// A log console collecting what it is sent, for the log and panic tests.
#pragma once

#include <stddef.h>

struct Collected {
    char text[8192];
    size_t length;
};

// A LogConsole's write: appends to the Collected its context points to, always ended in '\0'.
void collectWrite(void *context, const char *text, size_t length);
