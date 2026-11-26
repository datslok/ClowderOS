#include "progress.h"
#include "test.h"

TEST(timesAreReadOnePerLine) {
    struct TestTimes times = testTimesParse("0.5 first\n1.25 second\n");
    CHECK_EQUAL(times.count, 2);
    CHECK_EQUAL(testTimesFind(&times, "first"), 0.5);
    CHECK_EQUAL(testTimesFind(&times, "second"), 1.25);
    CHECK_EQUAL(testTimesFind(&times, "third"), -1.0);
    testTimesFree(&times);
}

// The file is ours, but it may be cut short or edited by hand: a bad line is skipped, never trusted.
TEST(badTimeLinesAreSkipped) {
    struct TestTimes times =
        testTimesParse("garbage\n-1 negative\n2\nnan notANumber\ninf endless\n 1 space\n1x odd\n\n" "0.25 good");
    CHECK_EQUAL(times.count, 1);
    CHECK_EQUAL(testTimesFind(&times, "good"), 0.25);
    testTimesFree(&times);
}

// A name seen twice keeps its last time, as setting it again does.
TEST(aRepeatedNameKeepsItsLastTime) {
    struct TestTimes times = testTimesParse("1 a\n2 a\n");
    CHECK_EQUAL(times.count, 1);
    CHECK_EQUAL(testTimesFind(&times, "a"), 2.0);
    testTimesSet(&times, "a", 3.0);
    testTimesSet(&times, "b", 4.0);
    CHECK_EQUAL(times.count, 2);
    CHECK_EQUAL(testTimesFind(&times, "a"), 3.0);
    CHECK_EQUAL(testTimesFind(&times, "b"), 4.0);
    testTimesFree(&times);
}

// In microseconds: most tests take less than a millisecond, which milliseconds would keep as 0.
TEST(writtenTimesReadBack) {
    struct TestTimes times = {};
    testTimesSet(&times, "fast", 0.000004);
    testTimesSet(&times, "slow", 2.5);
    struct TestText text = testTimesFormat(&times);
    CHECK_EQUAL(text.characters, "0.000004 fast\n2.500000 slow\n");
    struct TestTimes readBack = testTimesParse(text.characters);
    CHECK_EQUAL(testTimesFind(&readBack, "fast"), 0.000004);
    CHECK_EQUAL(testTimesFind(&readBack, "slow"), 2.5);
    testTimesFree(&readBack);
    testTextFree(&text);
    testTimesFree(&times);
}

TEST(aNewTestIsExpectedToTakeTheMeanOfTheKnownOnes) {
    struct TestTimes last = testTimesParse("1 a\n3 b\n");
    const char *names[] = {"a", "new", "b"};
    double expected[3] = {};
    testExpectedSeconds(names, 3, &last, expected);
    CHECK_EQUAL(expected[0], 1.0);
    CHECK_EQUAL(expected[1], 2.0);
    CHECK_EQUAL(expected[2], 3.0);
    testTimesFree(&last);
}

TEST(withNoTimesKnownEachTestIsExpectedToTakeOneSecond) {
    struct TestTimes last = {};
    const char *names[] = {"a", "b"};
    double expected[2] = {};
    testExpectedSeconds(names, 2, &last, expected);
    CHECK_EQUAL(expected[0], 1.0);
    CHECK_EQUAL(expected[1], 1.0);
}

// A quarter of the expected time done in 2 s: this run goes at twice last run's pace, so the 3 s left take 6.
TEST(theBarShowsTheShareDoneAndTheTimeLeftAtThisRunsPace) {
    struct TestProgress state = {
        .done = 1, .total = 4, .expectedDone = 1.0, .expectedTotal = 4.0, .elapsed = 2.0, .current = "third"};
    struct TestText line = testProgressLine(&state, 8);
    CHECK_EQUAL(line.characters, "[##------]  25%  1/4  ~6 s left  third");
    testTextFree(&line);
}

TEST(atTheStartTheTimeLeftIsAllOfIt) {
    struct TestProgress state = {.total = 2, .expectedTotal = 3.0, .current = "first"};
    struct TestText line = testProgressLine(&state, 4);
    CHECK_EQUAL(line.characters, "[----]   0%  0/2  ~3 s left  first");
    testTextFree(&line);
}

// With no time expected (every test faster than the times file keeps), the bar fills by the tests done.
TEST(withNoTimeExpectedTheBarCountsTests) {
    struct TestProgress state = {.done = 1, .total = 4, .elapsed = 0.5, .current = "second"};
    struct TestText line = testProgressLine(&state, 8);
    CHECK_EQUAL(line.characters, "[##------]  25%  1/4  ~0 s left  second");
    testTextFree(&line);
}

TEST(theBarNeverOverflows) {
    struct TestProgress beyond = {
        .done = 2, .total = 2, .expectedDone = 5.0, .expectedTotal = 4.0, .elapsed = 1.0, .current = ""};
    struct TestText line = testProgressLine(&beyond, 4);
    CHECK_EQUAL(line.characters, "[####] 100%  2/2  ~0 s left  ");
    testTextFree(&line);
    struct TestProgress empty = {.current = ""};
    line = testProgressLine(&empty, 4);
    CHECK_EQUAL(line.characters, "[----]   0%  0/0  ~0 s left  ");
    testTextFree(&line);
}

TEST(theLastLineSaysHowLongTheRunTook) {
    struct TestProgress state = {
        .done = 4, .total = 4, .expectedDone = 4.0, .expectedTotal = 4.0, .elapsed = 2.4, .current = ""};
    struct TestText line = testFinishedLine(&state, 8);
    CHECK_EQUAL(line.characters, "[########] 100%  4/4  done in 2 s");
    testTextFree(&line);
}

TEST(theTimesFileSitsBesideTheProgram) {
    const char *programs[] = {"build/tests.exe", "E:\\Code\\tests.exe", "tests.exe"};
    const char *files[] = {"build/test_times.txt", "E:\\Code\\test_times.txt", "test_times.txt"};
    for (int index = 0; index < 3; index++) {
        struct TestText path = testTimesFilePath(programs[index]);
        CHECK_EQUAL(path.characters, files[index]);
        testTextFree(&path);
    }
}

// Slowest first, ties in the order given, each with its share of the whole run.
TEST(theSlowestTestsAreListedFirst) {
    struct TestTimes times = testTimesParse("1 a\n3 b\n0 c\n1 d\n");
    struct TestText two = testSlowest(&times, 2);
    CHECK_EQUAL(two.characters, "   3.000 s   60.0%  b\n   1.000 s   20.0%  a\n");
    struct TestText all = testSlowest(&times, 9);
    CHECK_EQUAL(all.characters,
                "   3.000 s   60.0%  b\n   1.000 s   20.0%  a\n   1.000 s   20.0%  d\n" "   0.000 s    0.0%  c\n");
    testTextFree(&two);
    testTextFree(&all);
    testTimesFree(&times);
}

TEST(aRunThatTookNoTimeListsNoShares) {
    struct TestTimes times = testTimesParse("0 a\n");
    struct TestText text = testSlowest(&times, 1);
    CHECK_EQUAL(text.characters, "   0.000 s    0.0%  a\n");
    testTextFree(&text);
    testTimesFree(&times);
}
