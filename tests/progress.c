#include "progress.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

// Longest seconds field a times line can hold ("12345.678" is 9 characters); longer is not ours, so skipped.
constexpr size_t MAX_SECONDS_LENGTH = 31;

static char *copyText(const char *text, size_t length) {
    char *copy = testGrow(nullptr, length + 1);
    memcpy(copy, text, length);
    copy[length] = '\0';
    return copy;
}

// A linear search: a few thousand tests make a few million comparisons a run, milliseconds, so no hash table.
static struct TestTime *findTime(const struct TestTimes *times, const char *name) {
    for (int index = 0; index < times->count; index++) {
        if (strcmp(times->entries[index].name, name) == 0) {
            return &times->entries[index];
        }
    }
    return nullptr;
}

void testTimesSet(struct TestTimes *times, const char *name, double seconds) {
    struct TestTime *found = findTime(times, name);
    if (found != nullptr) {
        found->seconds = seconds;
        return;
    }
    if (times->count == times->capacity) {
        times->capacity = times->capacity == 0 ? 64 : times->capacity * 2;
        times->entries = testGrow(times->entries, (size_t)times->capacity * sizeof(*times->entries));
    }
    times->entries[times->count++] = (struct TestTime){.name = copyText(name, strlen(name)), .seconds = seconds};
}

double testTimesFind(const struct TestTimes *times, const char *name) {
    struct TestTime *found = findTime(times, name);
    return found != nullptr ? found->seconds : -1.0;
}

void testTimesFree(struct TestTimes *times) {
    for (int index = 0; index < times->count; index++) {
        free(times->entries[index].name);
    }
    free(times->entries);
    *times = (struct TestTimes){};
}

// One line of the times file, "0.012 name", into times; a line that is not that is skipped.
static void parseTimeLine(const char *line, size_t length, struct TestTimes *times) {
    const char *space = memchr(line, ' ', length);
    if (space == nullptr || space == line || (size_t)(space - line) > MAX_SECONDS_LENGTH ||
        space + 1 == line + length) {
        return;
    }
    char number[MAX_SECONDS_LENGTH + 1];
    size_t numberLength = (size_t)(space - line);
    memcpy(number, line, numberLength);
    number[numberLength] = '\0';
    char *end = nullptr;
    double seconds = strtod(number, &end);
    if (end != number + numberLength || !isfinite(seconds) || seconds < 0.0) {
        return;
    }
    char *name = copyText(space + 1, (size_t)(line + length - space - 1));
    testTimesSet(times, name, seconds);
    free(name);
}

struct TestTimes testTimesParse(const char *text) {
    struct TestTimes times = {};
    while (*text != '\0') {
        size_t length = strcspn(text, "\n");
        parseTimeLine(text, length, &times);
        text += length + (text[length] == '\n' ? 1 : 0);
    }
    return times;
}

struct TestText testTimesFormat(const struct TestTimes *times) {
    struct TestText text = {};
    for (int index = 0; index < times->count; index++) {
        testTextAppend(&text, "%.6f %s\n", times->entries[index].seconds, times->entries[index].name);
    }
    return text;
}

void testExpectedSeconds(const char *const *names, int count, const struct TestTimes *last, double *expected) {
    double knownSeconds = 0.0;
    int knownCount = 0;
    for (int index = 0; index < count; index++) {
        double seconds = testTimesFind(last, names[index]);
        if (seconds >= 0.0) {
            knownSeconds += seconds;
            knownCount++;
        }
    }
    double fallback = knownCount > 0 ? knownSeconds / knownCount : 1.0;
    for (int index = 0; index < count; index++) {
        double seconds = testTimesFind(last, names[index]);
        expected[index] = seconds >= 0.0 ? seconds : fallback;
    }
}

static void appendBar(struct TestText *text, double share, int barWidth) {
    int filled = (int)(share * barWidth);
    filled = filled < 0 ? 0 : (filled > barWidth ? barWidth : filled);
    testTextAppend(text, "[");
    for (int index = 0; index < barWidth; index++) {
        testTextAppend(text, "%c", index < filled ? '#' : '-');
    }
    testTextAppend(text, "]");
}

// The pace so far scales the expected rest: a run going slower than last time (a busy machine) says so. With no time
// expected (every test faster than the times file keeps), the share is of the tests done.
struct TestText testProgressLine(const struct TestProgress *state, int barWidth) {
    double share = state->expectedTotal > 0.0 ? state->expectedDone / state->expectedTotal
                   : state->total > 0         ? (double)state->done / state->total
                                              : 0.0;
    share = share < 0.0 ? 0.0 : (share > 1.0 ? 1.0 : share);
    double rest = fmax(state->expectedTotal - state->expectedDone, 0.0);
    double secondsLeft = state->expectedDone > 0.0 ? rest * state->elapsed / state->expectedDone : rest;
    struct TestText text = {};
    appendBar(&text, share, barWidth);
    testTextAppend(&text, " %3d%%  %d/%d  ~%ld s left  %s", (int)(share * 100.0), state->done, state->total,
                   lround(secondsLeft), state->current);
    return text;
}

struct TestText testFinishedLine(const struct TestProgress *state, int barWidth) {
    struct TestText text = {};
    appendBar(&text, 1.0, barWidth);
    testTextAppend(&text, " 100%%  %d/%d  done in %ld s", state->done, state->total, lround(state->elapsed));
    return text;
}

struct TestText testTimesFilePath(const char *program) {
    const char *slash = strrchr(program, '/');
    const char *backslash = strrchr(program, '\\');
    const char *last = slash > backslash ? slash : backslash;
    int folderLength = last == nullptr ? 0 : (int)(last - program + 1);
    struct TestText text = {};
    testTextAppend(&text, "%.*stest_times.txt", folderLength, program);
    return text;
}

// Slowest first; equal times keep the order given (qsort alone is not stable, so the index breaks ties).
static int slowerFirst(const void *left, const void *right) {
    const struct TestTime *const *a = left;
    const struct TestTime *const *b = right;
    if ((*a)->seconds != (*b)->seconds) {
        return (*a)->seconds > (*b)->seconds ? -1 : 1;
    }
    return *a < *b ? -1 : (*a > *b ? 1 : 0);
}

struct TestText testSlowest(const struct TestTimes *times, int shown) {
    double total = 0.0;
    const struct TestTime **sorted = testGrow(nullptr, ((size_t)times->count + 1) * sizeof(*sorted));
    for (int index = 0; index < times->count; index++) {
        total += times->entries[index].seconds;
        sorted[index] = &times->entries[index];
    }
    qsort(sorted, (size_t)times->count, sizeof(*sorted), slowerFirst);
    struct TestText text = {};
    for (int index = 0; index < shown && index < times->count; index++) {
        double share = total > 0.0 ? 100.0 * sorted[index]->seconds / total : 0.0;
        testTextAppend(&text, "%8.3f s  %5.1f%%  %s\n", sorted[index]->seconds, share, sorted[index]->name);
    }
    free(sorted);
    return text;
}

// "CONOUT$" is Windows' name for the window's own screen, opened as a plain file, so no Windows header is needed.
FILE *testConsoleOpen(void) {
    return fopen("CONOUT$", "w");
}

void testConsoleWrite(FILE *console, const struct TestText *line) {
    if (console == nullptr) {
        return;
    }
    fprintf(console, "%s\n", line->characters);
    fflush(console);
}
