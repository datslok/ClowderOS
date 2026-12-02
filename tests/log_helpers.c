#include "log_helpers.h"

#include "log/log.h"

void collectFromNow(struct Log *log, struct LogConsole *console, struct Collected *collected) {
    *console = (struct LogConsole){.write = collectWrite, .context = collected};
    logAddConsole(log, console);
    *collected = (struct Collected){0};
}

void collectWrite(void *context, const char *text, size_t length) {
    struct Collected *screen = context;
    for (size_t i = 0; i < length && screen->length + 1 < sizeof(screen->text); i++) {
        screen->text[screen->length++] = text[i];
    }
    screen->text[screen->length] = '\0';
}
