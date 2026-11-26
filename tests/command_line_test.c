#include "lib/command_line.h"
#include "test.h"

#include <string.h>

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

// The words of a line as "name" or "name=value" (value as read, quotes gone), "|" between them; "--" ends the
// kernel's words, the rest after "#".
static const char *wordsOf(const char *line) {
    static char text[512];
    size_t length = 0;
    struct CommandLineWord word;
    const char *at = line;
    while (commandLineNext(&at, &word)) {
        if (length > 0) {
            text[length++] = '|';
        }
        memcpy(text + length, word.name, word.nameLength);
        length += word.nameLength;
        if (word.value != nullptr) {
            text[length++] = '=';
            memcpy(text + length, word.value, word.valueLength);
            length += word.valueLength;
        }
    }
    if (*at != '\0') {
        text[length++] = '#';
        strcpy(text + length, at);
        length += strlen(at);
    }
    text[length] = '\0';
    return text;
}

// Linux's next_arg (lib/cmdline.c): words split at white space (isspace: space, tab, newline, vertical tab, form
// feed, carriage return), any run of it, before and after.
TEST(wordsAreSplitAtWhiteSpace) {
    CHECK_EQUAL(wordsOf("quiet loglevel=3"), "quiet|loglevel=3");
    CHECK_EQUAL(wordsOf("  a\tb\nc\vd\fe\rf  "), "a|b|c|d|e|f");
    CHECK_EQUAL(wordsOf(""), "");
    CHECK_EQUAL(wordsOf("   "), "");
}

// The first '=' splits the name from the value; "a=" has an empty value, "a" none (kernel/params.c, parse_one).
TEST(theFirstEqualsSignSplitsNameAndValue) {
    struct CommandLineWord word;
    const char *at = "a=b=c a= b";
    REQUIRE(commandLineNext(&at, &word));
    CHECK_EQUAL(word.nameLength, 1u);
    CHECK_EQUAL(word.valueLength, 3u);
    REQUIRE(commandLineNext(&at, &word));
    CHECK_EQUAL(word.valueLength, 0u);
    CHECK(word.value != nullptr);
    REQUIRE(commandLineNext(&at, &word));
    CHECK(word.value == nullptr);
    CHECK_EQUAL(word.nameLength, 1u);
}

// next_arg looks for '=' from the word's second character: a word starting with one has no value, unless a later
// '=' gives it one.
TEST(anEqualsSignFirstIsPartOfTheName) {
    CHECK_EQUAL(wordsOf("=x =a=b"), "=x|=a=b");
}

// "You can use \" around spaces, but can't escape \"": quotes protect spaces, are taken off the value's ends and a
// quoted word's ends, and stay anywhere else.
TEST(quotesProtectSpaces) {
    CHECK_EQUAL(wordsOf("param=\"spaces in here\" next"), "param=spaces in here|next");
    CHECK_EQUAL(wordsOf("\"a=b c\" next"), "a=b c|next");
    CHECK_EQUAL(wordsOf("\"two words\""), "two words");
    CHECK_EQUAL(wordsOf("a\"b c\"d e"), "a\"b c\"d|e");
    CHECK_EQUAL(wordsOf("a=x\"y\""), "a=x\"y\"");
}

// A quote never closed runs to the end of the line; a value of one quote is empty.
TEST(anOpenQuoteRunsToTheEnd) {
    CHECK_EQUAL(wordsOf("a=\"b c d"), "a=b c d");
    CHECK_EQUAL(wordsOf("a=\" b"), "a= b");
    CHECK_EQUAL(wordsOf("a=\""), "a=");
}

// parse_args stops at a bare "--": what follows is init's (Documentation/admin-guide/kernel-parameters.rst).
TEST(twoDashesEndTheKernelsWords) {
    CHECK_EQUAL(wordsOf("quiet -- single x=1"), "quiet#single x=1");
    CHECK_EQUAL(wordsOf("--"), "");
    CHECK_EQUAL(wordsOf("--x -- a"), "--x#a");
    CHECK_EQUAL(wordsOf("--=1 a"), "--=1|a");
    struct CommandLineWord word;
    const char *at = "a --";
    REQUIRE(commandLineNext(&at, &word));
    CHECK_EQUAL(commandLineNext(&at, &word), false);
    CHECK(word.name != nullptr);
    CHECK_EQUAL(commandLineNext(&at, &word), false);
    CHECK(word.name == nullptr);
}

static bool nameIs(const char *line, const char *name) {
    struct CommandLineWord word;
    const char *at = line;
    REQUIRE(commandLineNext(&at, &word));
    return commandLineNameIs(&word, name);
}

// "Hyphens (dashes) and underscores are equivalent in parameter names"; otherwise exact, and case-sensitive
// (kernel-parameters.rst; kernel/params.c, parameqn).
TEST(namesMatchWithDashesAsUnderscores) {
    CHECK(nameIs("ignore_loglevel", "ignore_loglevel"));
    CHECK(nameIs("ignore-loglevel", "ignore_loglevel"));
    CHECK(nameIs("test_exit=1", "test-exit"));
    CHECK(!nameIs("Quiet", "quiet"));
    CHECK(!nameIs("quie", "quiet"));
    CHECK(!nameIs("quieter", "quiet"));
    CHECK(!nameIs("console.font=8x16", "console"));
}
