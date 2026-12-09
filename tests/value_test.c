#include "lib/errno.h"
#include "lib/value.h"
#include "test.h"

#include <string.h>

// Linux's rules for a setting's value (lib/kstrtox.c, lib/cmdline.c), on text that need not end in '\0'.

static int boolOf(const char *text, bool *value) {
    return valueParseBool(text, strlen(text), value);
}

// kstrtobool: "returns 0 iff the first character is one of 'EeYyTt1DdNnFf0', or [oO][NnFf] for "on" and "off"";
// the rest is not read.
TEST(booleansAreLinuxs) {
    bool value = false;
    const char *yes[] = {"y", "Y", "t", "T", "1", "e", "E", "yes", "true", "enable", "on", "ON", "oN"};
    for (size_t index = 0; index < sizeof(yes) / sizeof(yes[0]); index++) {
        value = false;
        CHECK_EQUAL(boolOf(yes[index], &value), 0);
        CHECK_EQUAL(value, true);
    }
    const char *no[] = {"n", "N", "f", "F", "0", "d", "D", "no", "false", "disable", "off", "OFF", "oF"};
    for (size_t index = 0; index < sizeof(no) / sizeof(no[0]); index++) {
        value = true;
        CHECK_EQUAL(boolOf(no[index], &value), 0);
        CHECK_EQUAL(value, false);
    }
}

// Anything else is -EINVAL, the value left alone; only the given length is read.
TEST(otherBooleansAreRefused) {
    bool value = true;
    const char *bad[] = {"", "o", "omg", "2", "x", " y"};
    for (size_t index = 0; index < sizeof(bad) / sizeof(bad[0]); index++) {
        CHECK_EQUAL(boolOf(bad[index], &value), -EINVAL);
        CHECK_EQUAL(value, true);
    }
    CHECK_EQUAL(valueParseBool("on", 1, &value), -EINVAL);
    CHECK_EQUAL(valueParseBool("yx", 0, &value), -EINVAL);
}

static int signedOf(const char *text, int64_t *value) {
    return valueParseSigned(text, strlen(text), value);
}

static int unsignedOf(const char *text, uint64_t *value) {
    return valueParseUnsigned(text, strlen(text), value);
}

// kstrtoll with base 0: "0x" (any case) and a hex digit for hex, a leading 0 for octal, else decimal; one sign; one
// trailing newline allowed.
TEST(integersTakeLinuxsBases) {
    int64_t value = 0;
    CHECK_EQUAL(signedOf("42", &value), 0);
    CHECK_EQUAL(value, 42);
    CHECK_EQUAL(signedOf("-7", &value), 0);
    CHECK_EQUAL(value, -7);
    CHECK_EQUAL(signedOf("+7", &value), 0);
    CHECK_EQUAL(value, 7);
    CHECK_EQUAL(signedOf("0x1f", &value), 0);
    CHECK_EQUAL(value, 31);
    CHECK_EQUAL(signedOf("0X1F", &value), 0);
    CHECK_EQUAL(value, 31);
    CHECK_EQUAL(signedOf("-0x10", &value), 0);
    CHECK_EQUAL(value, -16);
    CHECK_EQUAL(signedOf("017", &value), 0);
    CHECK_EQUAL(value, 15);
    CHECK_EQUAL(signedOf("0", &value), 0);
    CHECK_EQUAL(value, 0);
    CHECK_EQUAL(signedOf("12\n", &value), 0);
    CHECK_EQUAL(value, 12);
}

// -EINVAL for what is not a number, the value left alone: an octal 8, "0x" without a digit, text after the digits,
// two signs, nothing.
TEST(malformedIntegersAreRefused) {
    int64_t value = 5;
    const char *bad[] = {"", "-", "+", "08", "0x", "0xg", "12a", "1 2", "--1", "-+1", "+-1", " 1", "12\n\n", "abc"};
    for (size_t index = 0; index < sizeof(bad) / sizeof(bad[0]); index++) {
        CHECK_EQUAL(signedOf(bad[index], &value), -EINVAL);
    }
    CHECK_EQUAL(value, 5);
}

// -ERANGE past 64 bits, at the exact edges.
TEST(integersPastTheirRangeAreRefused) {
    int64_t value = 5;
    CHECK_EQUAL(signedOf("9223372036854775807", &value), 0);
    CHECK_EQUAL(value, INT64_MAX);
    CHECK_EQUAL(signedOf("-9223372036854775808", &value), 0);
    CHECK_EQUAL(value, INT64_MIN);
    CHECK_EQUAL(signedOf("9223372036854775808", &value), -ERANGE);
    CHECK_EQUAL(signedOf("-9223372036854775809", &value), -ERANGE);
    CHECK_EQUAL(signedOf("99999999999999999999999", &value), -ERANGE);
    CHECK_EQUAL(value, INT64_MIN);
}

// kstrtoull: a '+' but no '-'; up to 2^64 - 1.
TEST(unsignedIntegersTakeNoMinus) {
    uint64_t value = 5;
    CHECK_EQUAL(unsignedOf("+5", &value), 0);
    CHECK_EQUAL(value, 5u);
    CHECK_EQUAL(unsignedOf("18446744073709551615", &value), 0);
    CHECK_EQUAL(value, UINT64_MAX);
    CHECK_EQUAL(unsignedOf("0xffffffffffffffff", &value), 0);
    CHECK_EQUAL(value, UINT64_MAX);
    CHECK_EQUAL(unsignedOf("18446744073709551616", &value), -ERANGE);
    CHECK_EQUAL(unsignedOf("-1", &value), -EINVAL);
    CHECK_EQUAL(value, UINT64_MAX);
}

static int sizeOf(const char *text, uint64_t *value) {
    return valueParseSize(text, strlen(text), value);
}

// memparse: a number in any base, then perhaps one of K M G T P E in any case, each 1024 times the one before.
TEST(sizesTakeLinuxsSuffixes) {
    uint64_t value = 0;
    CHECK_EQUAL(sizeOf("12", &value), 0);
    CHECK_EQUAL(value, 12u);
    CHECK_EQUAL(sizeOf("4K", &value), 0);
    CHECK_EQUAL(value, 4096u);
    CHECK_EQUAL(sizeOf("64m", &value), 0);
    CHECK_EQUAL(value, 64u << 20);
    CHECK_EQUAL(sizeOf("1g", &value), 0);
    CHECK_EQUAL(value, 1ull << 30);
    CHECK_EQUAL(sizeOf("2T", &value), 0);
    CHECK_EQUAL(value, 2ull << 40);
    CHECK_EQUAL(sizeOf("3p", &value), 0);
    CHECK_EQUAL(value, 3ull << 50);
    CHECK_EQUAL(sizeOf("5E", &value), 0);
    CHECK_EQUAL(value, 5ull << 60);
    CHECK_EQUAL(sizeOf("0x10k", &value), 0);
    CHECK_EQUAL(value, 16u << 10);
}

// Stricter than memparse, which leaves the rest of the text to its caller and saturates or wraps on overflow: a
// size is the whole value, and one past 64 bits is a mistake.
TEST(malformedSizesAreRefused) {
    uint64_t value = 5;
    const char *bad[] = {"", "M", "1MB", "1.5G", "1 M", "-1M", "4KK", "08M"};
    for (size_t index = 0; index < sizeof(bad) / sizeof(bad[0]); index++) {
        CHECK_EQUAL(sizeOf(bad[index], &value), -EINVAL);
    }
    CHECK_EQUAL(sizeOf("16E", &value), -ERANGE);
    CHECK_EQUAL(sizeOf("18446744073709551616", &value), -ERANGE);
    CHECK_EQUAL(value, 5u);
    CHECK_EQUAL(sizeOf("15E", &value), 0);
    CHECK_EQUAL(value, 15ull << 60);
}

TEST(valueIsTheWholeWordOnly) {
    CHECK(valueIs("force,verbose", 5, "force"));
    CHECK(!valueIs("forced", 6, "force"));
    CHECK(!valueIs("forc", 4, "force"));
    CHECK(!valueIs("", 0, "force"));
    CHECK(valueIs("", 0, ""));
}

struct Words {
    char seen[8][16];
    size_t count;
    size_t refuseAt;
};

// Records each word, refusing the one at refuseAt with -EINVAL.
static int takeWord(void *context, const char *word, size_t length) {
    struct Words *words = context;
    if (words->count == words->refuseAt) {
        return -EINVAL;
    }
    memcpy(words->seen[words->count], word, length);
    words->seen[words->count][length] = '\0';
    words->count++;
    return 0;
}

// As Linux's strsep(&str, ",") loops (hpet_setup, mitigations=): every word, the empty ones too, within the length.
TEST(eachWordSplitsAtCommas) {
    struct Words words = {.refuseAt = 99};
    CHECK_EQUAL(valueEachWord(",a,bc,,d,ignored", 9, takeWord, &words), 0);
    REQUIRE_EQUAL(words.count, 6u);
    CHECK_EQUAL(words.seen[0], "");
    CHECK_EQUAL(words.seen[1], "a");
    CHECK_EQUAL(words.seen[2], "bc");
    CHECK_EQUAL(words.seen[3], "");
    CHECK_EQUAL(words.seen[4], "d");
    CHECK_EQUAL(words.seen[5], "");
}

TEST(eachWordGivesAnEmptyValueOneWord) {
    struct Words words = {.refuseAt = 99};
    CHECK_EQUAL(valueEachWord("", 0, takeWord, &words), 0);
    REQUIRE_EQUAL(words.count, 1u);
    CHECK_EQUAL(words.seen[0], "");
}

TEST(eachWordStopsAtTheFirstRefusal) {
    struct Words words = {.refuseAt = 1};
    CHECK_EQUAL(valueEachWord("a,b,c", 5, takeWord, &words), -EINVAL);
    CHECK_EQUAL(words.count, 1u);
}

// A bare name has no value to split, as hpet's and mitigations' handlers refuse it.
TEST(eachWordRefusesNoValue) {
    struct Words words = {.refuseAt = 99};
    CHECK_EQUAL(valueEachWord(nullptr, 0, takeWord, &words), -EINVAL);
    CHECK_EQUAL(words.count, 0u);
}
