#include "test.h"

#include <string.h>

// Tests of the framework itself: each runs a body meant to fail through testRun and looks at what was recorded.

// Set by bodies that get past the line under test, so a test can see whether a failure stopped them.
static bool reachedEnd = false;

// Runs one body as a test of its own; the caller frees the outcome.
static struct TestOutcome runBody(TestFunction body) {
    struct Test test = {.name = "body", .function = body, .file = __FILE__, .line = __LINE__};
    struct TestOutcome outcome = {};
    reachedEnd = false;
    testRun(&test, &outcome);
    return outcome;
}

// Whether the recorded messages hold this text.
static bool said(const struct TestOutcome *outcome, const char *text) {
    return outcome->messages.characters != nullptr && strstr(outcome->messages.characters, text) != nullptr;
}

static void passingBody(void) {
    CHECK(1 + 1 == 2);
    CHECK_EQUAL(2 + 2, 4);
    reachedEnd = true;
}

TEST(passingChecksRecordNothing) {
    struct TestOutcome outcome = runBody(passingBody);
    CHECK_EQUAL(outcome.failureCount, 0);
    CHECK(outcome.messages.characters == nullptr);
    CHECK(reachedEnd);
    testOutcomeFree(&outcome);
}

static void twoFailedChecksBody(void) {
    CHECK(1 > 2);
    CHECK(3 > 4);
    reachedEnd = true;
}

TEST(failedCheckKeepsGoing) {
    struct TestOutcome outcome = runBody(twoFailedChecksBody);
    CHECK_EQUAL(outcome.failureCount, 2);
    CHECK(said(&outcome, "framework_test.c:"));
    CHECK(said(&outcome, "CHECK(1 > 2) failed"));
    CHECK(said(&outcome, "CHECK(3 > 4) failed"));
    CHECK(reachedEnd);
    testOutcomeFree(&outcome);
}

static void requireBody(void) {
    REQUIRE(1 > 2);
    reachedEnd = true;
}

TEST(failedRequireStopsTheTest) {
    struct TestOutcome outcome = runBody(requireBody);
    CHECK_EQUAL(outcome.failureCount, 1);
    CHECK(said(&outcome, "CHECK(1 > 2) failed"));
    CHECK(!reachedEnd);
    testOutcomeFree(&outcome);
}

static void requireInHelper(void) {
    REQUIRE_EQUAL(1, 2);
}

static void requireInHelperBody(void) {
    requireInHelper();
    reachedEnd = true;
}

// A REQUIRE in a helper stops the whole test, not just the helper.
TEST(requireStopsFromAHelper) {
    struct TestOutcome outcome = runBody(requireInHelperBody);
    CHECK_EQUAL(outcome.failureCount, 1);
    CHECK(said(&outcome, "CHECK_EQUAL(1, 2) failed: 1 != 2"));
    CHECK(!reachedEnd);
    testOutcomeFree(&outcome);
}

static void integersBody(void) {
    CHECK_EQUAL(-1, 4294967295u);
    CHECK_EQUAL((long long)INTMAX_MIN, 5);
    CHECK_EQUAL(-5, 5);
    CHECK_EQUAL(5, 5u);
    CHECK_EQUAL((unsigned char)200, 200);
}

// Integers compare by value across signs and widths; both values are printed.
TEST(integersCompareByValue) {
    struct TestOutcome outcome = runBody(integersBody);
    CHECK_EQUAL(outcome.failureCount, 3);
    CHECK(said(&outcome, "failed: -1 != 4294967295"));
    CHECK(said(&outcome, "failed: -5 != 5"));
    CHECK(said(&outcome, "failed: -9223372036854775808 != 5"));
    testOutcomeFree(&outcome);
}

static void textBody(void) {
    char copy[] = "kernel";
    CHECK_EQUAL(copy, "kernel");
    CHECK_EQUAL("a b", "a  b");
    CHECK_EQUAL("line\n", "line\t\"\\\x01");
    CHECK_EQUAL((const char *)nullptr, "x");
}

// Text compares as text, not as addresses, and prints quoted with escapes, so stray spaces and newlines show.
TEST(textComparesAsText) {
    struct TestOutcome outcome = runBody(textBody);
    CHECK_EQUAL(outcome.failureCount, 3);
    CHECK(said(&outcome, "failed: \"a b\" != \"a  b\""));
    CHECK(said(&outcome, "failed: \"line\\n\" != \"line\\t\\\"\\\\\\x01\""));
    CHECK(said(&outcome, "failed: (null text) != \"x\""));
    testOutcomeFree(&outcome);
}

static void boolCharacterPointerBody(void) {
    int number = 0;
    CHECK_EQUAL(1 > 2, true);
    CHECK_EQUAL((bool)false, true);
    CHECK_EQUAL('a', 'b');
    CHECK_EQUAL((char)'\n', 'b');
    CHECK_EQUAL(&number, &number);
    CHECK_EQUAL(&number, nullptr);
}

TEST(boolsCharactersAndPointersPrintReadably) {
    struct TestOutcome outcome = runBody(boolCharacterPointerBody);
    CHECK_EQUAL(outcome.failureCount, 5);
    // 1 > 2 is an int in C, so it prints as a number; a bool prints as true or false.
    CHECK(said(&outcome, "failed: 0 != true"));
    CHECK(said(&outcome, "failed: false != true"));
    // 'a' is an int in C too; a char prints quoted.
    CHECK(said(&outcome, "failed: 97 != 98"));
    CHECK(said(&outcome, "failed: '\\n' != 98"));
    CHECK(said(&outcome, " != 0x0"));
    testOutcomeFree(&outcome);
}

static void realsBody(void) {
    CHECK_EQUAL(0.5, 0.5);
    CHECK_EQUAL(2.0, 2);
    CHECK_EQUAL(0.1 + 0.2, 0.3);
    CHECK_EQUAL(1.5, 2);
    CHECK_EQUAL(-0.25f, 0.25);
}

// Reals compare exactly, an integer by its value, and print every digit that tells two apart.
TEST(realsCompareExactly) {
    struct TestOutcome outcome = runBody(realsBody);
    CHECK_EQUAL(outcome.failureCount, 3);
    CHECK(said(&outcome, "failed: 0.30000000000000004 != 0.29999999999999999"));
    CHECK(said(&outcome, "failed: 1.5 != 2"));
    CHECK(said(&outcome, "failed: -0.25 != 0.25"));
    testOutcomeFree(&outcome);
}

TEST(namesFilterTests) {
    char *wanted[] = {"page", "slab"};
    CHECK(testIsWanted("anything", 0, wanted));
    CHECK(testIsWanted("pageCountRoundsUp", 2, wanted));
    CHECK(testIsWanted("slabFreesAll", 2, wanted));
    CHECK(!testIsWanted("heapGrows", 2, wanted));
}
