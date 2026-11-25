#pragma once

#include "test.h"

#include <stdio.h>

// The test run's progress bar (docs/architecture/tests.md): a line as each test starts, scrolling down, filled by the
// share of the expected time done (each test expected to take as long as last run, kept in a times file beside
// tests.exe), with the time left and the test running.

struct TestTime {
    char *name;
    double seconds;
};

// Seconds per test name, in the order first set; each name once.
struct TestTimes {
    struct TestTime *entries;
    int count;
    int capacity;
};

// The times file: a line per test, its seconds then its name. Lines that are not that are skipped.
struct TestTimes testTimesParse(const char *text);
struct TestText testTimesFormat(const struct TestTimes *times);
void testTimesFree(struct TestTimes *times);

// Sets a name's seconds, adding the name (copied) when new.
void testTimesSet(struct TestTimes *times, const char *name, double seconds);

// A name's seconds, or -1 when it has none.
double testTimesFind(const struct TestTimes *times, const char *name);

// How long each test is expected to take: last run's time, else the mean of the known ones (1 s with none known).
void testExpectedSeconds(const char *const *names, int count, const struct TestTimes *last, double *expected);

struct TestProgress {
    int done;
    int total;
    double expectedDone;  // the expected seconds of the tests done
    double expectedTotal; // and of all of them
    double elapsed;       // the seconds this run has taken so far
    const char *current;  // the test running
};

// The bar barWidth characters wide, the share done, the count, the time left at this run's pace, the test.
struct TestText testProgressLine(const struct TestProgress *state, int barWidth);

// The run's last line: the bar full and the whole run's time.
struct TestText testFinishedLine(const struct TestProgress *state, int barWidth);

// The times file beside the program, from the program's path as the command line gave it.
struct TestText testTimesFilePath(const char *program);

// For --times: the shown slowest tests, slowest first, each with its seconds and share of the whole run.
struct TestText testSlowest(const struct TestTimes *times, int shown);

// The window's own screen, so the bar shows while the results go to a log; nullptr with no window.
FILE *testConsoleOpen(void);
void testConsoleWrite(FILE *console, const struct TestText *line);
