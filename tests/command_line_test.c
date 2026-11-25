#include "lib/command_line.h"
#include "test.h"

TEST(aWordOnTheCommandLineIsFound) {
    CHECK_EQUAL(commandLineHas("test-exit", "test-exit"), true);
    CHECK_EQUAL(commandLineHas("quiet test-exit loglevel=3", "test-exit"), true);
    CHECK_EQUAL(commandLineHas("  quiet\ttest-exit  ", "test-exit"), true);
}

// Only whole words count, as Linux splits its command line at white space: a word inside another is not it.
TEST(onlyWholeWordsCount) {
    CHECK_EQUAL(commandLineHas("test-exit2", "test-exit"), false);
    CHECK_EQUAL(commandLineHas("no-test-exit", "test-exit"), false);
    CHECK_EQUAL(commandLineHas("test", "test-exit"), false);
    CHECK_EQUAL(commandLineHas("test-exit=0", "test-exit"), false);
}

// Limine gives no command line when the entry sets none: nothing is on it.
TEST(anEmptyOrMissingCommandLineHasNothing) {
    CHECK_EQUAL(commandLineHas("", "test-exit"), false);
    CHECK_EQUAL(commandLineHas("   ", "test-exit"), false);
    CHECK_EQUAL(commandLineHas(nullptr, "test-exit"), false);
}
