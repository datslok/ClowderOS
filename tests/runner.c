#include "progress.h"
#include "test.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

constexpr int PROGRESS_BAR_WIDTH = 30;
constexpr int SLOWEST_SHOWN = 30;

// The test runner's own clock: timing the run is not the kernel, so rule 8's clock interface does not apply here.
static double secondsNow(void) {
    struct timespec now;
    timespec_get(&now, TIME_UTC);
    return (double)now.tv_sec + (double)now.tv_nsec / 1e9;
}

// A file's whole text, or empty text when it cannot be read (no times file before the first run).
static struct TestText readFile(const char *path) {
    struct TestText text = {};
    testTextAppend(&text, "%s", "");
    FILE *file = fopen(path, "rb");
    if (file == nullptr) {
        return text;
    }
    char buffer[4096];
    size_t read;
    while ((read = fread(buffer, 1, sizeof(buffer), file)) > 0) {
        testTextAppend(&text, "%.*s", (int)read, buffer);
    }
    fclose(file);
    return text;
}

// This run's times replace last run's; tests not run this time keep theirs, so a filtered run loses nothing.
static void saveTimes(const char *path, struct TestTimes *times) {
    FILE *file = fopen(path, "wb");
    if (file == nullptr) {
        return;
    }
    struct TestText text = testTimesFormat(times);
    fputs(text.characters != nullptr ? text.characters : "", file);
    fclose(file);
    testTextFree(&text);
}

// Files register in no fixed order, so tests run sorted by file and line: the same order every run.
static int compareTests(const void *left, const void *right) {
    const struct Test *a = left;
    const struct Test *b = right;
    int byFile = strcmp(a->file, b->file);
    return byFile != 0 ? byFile : a->line - b->line;
}

// Prints a failed test's messages; returns whether it passed.
static bool report(const struct Test *test, const struct TestOutcome *outcome) {
    if (outcome->failureCount == 0) {
        return true;
    }
    printf("FAILED %s\n%s", test->name, outcome->messages.characters);
    return false;
}

// tests.exe [--times] [name...]: runs every test, or those whose names contain one of the given parts, with the
// progress bar on the window. --times lists the slowest tests after. Exit code 1 on a failure, or when nothing matches
// (a typo, not a pass).
int main(int argumentCount, char **arguments) {
    bool showTimes = false;
    char **wanted = testGrow(nullptr, (size_t)argumentCount * sizeof(*wanted));
    int wantedCount = 0;
    for (int index = 1; index < argumentCount; index++) {
        if (strcmp(arguments[index], "--times") == 0) {
            showTimes = true;
        } else {
            wanted[wantedCount++] = arguments[index];
        }
    }

    int allCount = 0;
    struct Test *all = testAll(&allCount);
    qsort(all, (size_t)allCount, sizeof(*all), compareTests);
    const struct Test **chosen = testGrow(nullptr, ((size_t)allCount + 1) * sizeof(*chosen));
    const char **names = testGrow(nullptr, ((size_t)allCount + 1) * sizeof(*names));
    int chosenCount = 0;
    for (int index = 0; index < allCount; index++) {
        if (testIsWanted(all[index].name, wantedCount, wanted)) {
            names[chosenCount] = all[index].name;
            chosen[chosenCount++] = &all[index];
        }
    }
    if (chosenCount == 0) {
        puts("No test matches.");
        return 1;
    }

    struct TestText timesPath = testTimesFilePath(arguments[0]);
    struct TestText timesText = readFile(timesPath.characters);
    struct TestTimes times = testTimesParse(timesText.characters);
    double *expected = testGrow(nullptr, (size_t)chosenCount * sizeof(*expected));
    testExpectedSeconds(names, chosenCount, &times, expected);

    struct TestProgress state = {.total = chosenCount, .current = ""};
    for (int index = 0; index < chosenCount; index++) {
        state.expectedTotal += expected[index];
    }
    FILE *console = testConsoleOpen();
    struct TestTimes thisRun = {};
    int failedCount = 0;
    double runStart = secondsNow();

    for (int index = 0; index < chosenCount; index++) {
        state.current = chosen[index]->name;
        state.elapsed = secondsNow() - runStart;
        struct TestText line = testProgressLine(&state, PROGRESS_BAR_WIDTH);
        testConsoleWrite(console, &line);
        testTextFree(&line);

        double testStart = secondsNow();
        struct TestOutcome outcome = {};
        testRun(chosen[index], &outcome);
        double seconds = secondsNow() - testStart;
        testTimesSet(&times, chosen[index]->name, seconds);
        testTimesSet(&thisRun, chosen[index]->name, seconds);
        state.done++;
        state.expectedDone += expected[index];
        if (!report(chosen[index], &outcome)) {
            failedCount++;
        }
        testOutcomeFree(&outcome);
    }

    state.elapsed = secondsNow() - runStart;
    struct TestText finished = testFinishedLine(&state, PROGRESS_BAR_WIDTH);
    testConsoleWrite(console, &finished);
    saveTimes(timesPath.characters, &times);

    if (failedCount > 0) {
        printf("%d of %d tests failed\n", failedCount, chosenCount);
    } else {
        printf("%d tests passed\n", chosenCount);
    }
    if (showTimes) {
        struct TestText slowest = testSlowest(&thisRun, SLOWEST_SHOWN);
        fputs(slowest.characters != nullptr ? slowest.characters : "", stdout);
        testTextFree(&slowest);
    }
    // The rest is freed by the program's end.
    return failedCount == 0 ? 0 : 1;
}
