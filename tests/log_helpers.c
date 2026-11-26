#include "log_helpers.h"

void screenWrite(void *context, const char *text, size_t length) {
    struct Screen *screen = context;
    for (size_t i = 0; i < length && screen->length + 1 < sizeof(screen->text); i++) {
        screen->text[screen->length++] = text[i];
    }
    screen->text[screen->length] = '\0';
}
