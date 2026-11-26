#include <stddef.h>
#include <stdint.h>

#include "lib/format.h"
#include "test.h"

// The behaviour checked is C's printf (C23 7.23.6.1), which Linux's vsnprintf follows for this subset; %p is Linux's
// %px (docs.kernel.org core-api/printk-formats.html). The test build has 32-bit long (Windows), the kernel 64-bit:
// tests pass values with exact types so they mean the same on both.

static char text[128];

static const char *formatted(const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    formatTextList(text, sizeof(text), format, arguments);
    va_end(arguments);
    return text;
}

TEST(plainTextIsCopied) {
    CHECK_EQUAL(formatted("hello"), "hello");
    CHECK_EQUAL(formatted(""), "");
    CHECK_EQUAL(formatted("100%%"), "100%");
}

TEST(signedIntegersPrintInDecimal) {
    CHECK_EQUAL(formatted("%d %i", 42, -7), "42 -7");
    CHECK_EQUAL(formatted("%d", 0), "0");
    CHECK_EQUAL(formatted("%d", INT32_MIN), "-2147483648");
    CHECK_EQUAL(formatted("%lld", (long long)INT64_MIN), "-9223372036854775808");
    CHECK_EQUAL(formatted("%lld", (long long)INT64_MAX), "9223372036854775807");
}

TEST(unsignedIntegersPrintInTheirBase) {
    CHECK_EQUAL(formatted("%u", UINT32_MAX), "4294967295");
    CHECK_EQUAL(formatted("%llu", (unsigned long long)UINT64_MAX), "18446744073709551615");
    CHECK_EQUAL(formatted("%x %X", 0xbeefu, 0xbeefu), "beef BEEF");
    CHECK_EQUAL(formatted("%o", 8u), "10");
    CHECK_EQUAL(formatted("%llx", (unsigned long long)0xffffffff80001234), "ffffffff80001234");
}

// hh and h cut the promoted int back to char and short; z reads a size_t.
TEST(lengthModifiersPickTheArgumentsSize) {
    CHECK_EQUAL(formatted("%hhd %hhu", 300, 300), "44 44");
    CHECK_EQUAL(formatted("%hd %hx", 70000, 70000), "4464 1170");
    CHECK_EQUAL(formatted("%zu", (size_t)SIZE_MAX), "18446744073709551615");
    CHECK_EQUAL(formatted("%zd", (ptrdiff_t)-5), "-5");
    CHECK_EQUAL(formatted("%ld", (long)-12), "-12");
}

TEST(widthPadsWithSpacesOnTheLeft) {
    CHECK_EQUAL(formatted("[%5d]", 42), "[   42]");
    CHECK_EQUAL(formatted("[%-5d]", 42), "[42   ]");
    CHECK_EQUAL(formatted("[%2d]", 12345), "[12345]");
    CHECK_EQUAL(formatted("[%*d]", 4, 7), "[   7]");
    CHECK_EQUAL(formatted("[%*d]", -4, 7), "[7   ]");
    CHECK_EQUAL(formatted("[%5s]", "ab"), "[   ab]");
    CHECK_EQUAL(formatted("[%-3c]", 'z'), "[z  ]");
}

// Linux's line prefix, [%5lu.%06lu], needs both kinds of padding.
TEST(zeroFlagPadsNumbersWithZerosAfterTheSign) {
    CHECK_EQUAL(formatted("[%5u.%06u]", 0u, 0u), "[    0.000000]");
    CHECK_EQUAL(formatted("%05d", -42), "-0042");
    CHECK_EQUAL(formatted("%08x", 0xbeefu), "0000beef");
    CHECK_EQUAL(formatted("[%-05d]", 3), "[3    ]");
}

TEST(precisionSetsTheLeastDigits) {
    CHECK_EQUAL(formatted("%.3d", 7), "007");
    CHECK_EQUAL(formatted("%.3d", -7), "-007");
    CHECK_EQUAL(formatted("[%6.3d]", 7), "[   007]");
    CHECK_EQUAL(formatted("[%06.3d]", 7), "[   007]");
    CHECK_EQUAL(formatted("[%.0d]", 0), "[]");
    CHECK_EQUAL(formatted("[%.*x]", 4, 0xau), "[000a]");
    CHECK_EQUAL(formatted("[%.*d]", -5, 0), "[0]");
}

TEST(precisionCutsStrings) {
    CHECK_EQUAL(formatted("%.3s", "abcdef"), "abc");
    CHECK_EQUAL(formatted("%.*s", 2, "abcdef"), "ab");
    CHECK_EQUAL(formatted("[%5.2s]", "abcdef"), "[   ab]");
    CHECK_EQUAL(formatted("%.10s", "abc"), "abc");
}

// Only the precision's bytes are read: the text need not end within the buffer.
TEST(aCutStringIsNotReadPastItsPrecision) {
    const char unterminated[3] = {'a', 'b', 'c'};
    CHECK_EQUAL(formatted("%.3s", unterminated), "abc");
    // Not a real address: reading even its first byte crashes the test.
    CHECK_EQUAL(formatted("[%.0s]", (const char *)(uintptr_t)1), "[]");
}

TEST(signFlagsShowPlusOrSpace) {
    CHECK_EQUAL(formatted("%+d %+d", 5, -5), "+5 -5");
    CHECK_EQUAL(formatted("% d % d", 5, -5), " 5 -5");
    CHECK_EQUAL(formatted("%+ d", 5), "+5");
}

TEST(alternateFlagMarksTheBase) {
    CHECK_EQUAL(formatted("%#x %#X", 0xffu, 0xffu), "0xff 0XFF");
    CHECK_EQUAL(formatted("%#o", 8u), "010");
    CHECK_EQUAL(formatted("%#x", 0u), "0");
    CHECK_EQUAL(formatted("%#o", 0u), "0");
    CHECK_EQUAL(formatted("%#.5o", 8u), "00010");
    CHECK_EQUAL(formatted("%#08x", 0xffu), "0x0000ff");
}

TEST(charactersAndStringsPrint) {
    CHECK_EQUAL(formatted("%c%c", 'o', 'k'), "ok");
    CHECK_EQUAL(formatted("%s: %s", "boot", "ok"), "boot: ok");
}

// Linux prints "(null)" for a null string rather than following it.
TEST(aNullStringPrintsNull) {
    CHECK_EQUAL(formatted("%s", (const char *)nullptr), "(null)");
}

// Linux's %px: the raw address in 16 lowercase hex digits, no 0x.
TEST(pointersPrintAsSixteenHexDigits) {
    CHECK_EQUAL(formatted("%p", (void *)(uintptr_t)0x1234), "0000000000001234");
    CHECK_EQUAL(formatted("%p", (void *)nullptr), "0000000000000000");
    CHECK_EQUAL(formatted("%p", (void *)(uintptr_t)0xffffffff80001234), "ffffffff80001234");
}

// An unknown conversion prints as written, so a mistake shows in the log instead of eating an argument.
TEST(anUnknownConversionPrintsAsWritten) {
    CHECK_EQUAL(formatted("%q %d", 5), "%q 5");
    CHECK_EQUAL(formatted("%f %d", 5), "%f 5");
    CHECK_EQUAL(formatted("ends with %"), "ends with %");
}

// As C's vsnprintf: the buffer always ends in '\0', the rest is cut, and the length the whole text needs comes back.
TEST(aShortBufferIsCutAndEnded) {
    char small[6] = "xxxxx";
    CHECK_EQUAL(formatText(small, sizeof(small), "%s", "kernel panic"), (size_t)12);
    CHECK_EQUAL(small, "kerne");
    CHECK_EQUAL(formatText(small, sizeof(small), "%8d", 1), (size_t)8);
    CHECK_EQUAL(small, "     ");
    CHECK_EQUAL(formatText(small, sizeof(small), "abcde"), (size_t)5);
    CHECK_EQUAL(small, "abcde");
}

TEST(aZeroSizedBufferIsNotTouched) {
    char guard = '#';
    CHECK_EQUAL(formatText(&guard, 0, "%d", 12345), (size_t)5);
    CHECK_EQUAL(guard, '#');
    CHECK_EQUAL(formatText(nullptr, 0, "%s", "abc"), (size_t)3);
}

// A width from data (%*d) can be huge: it is counted, not written past the buffer.
TEST(aHugeWidthStaysInsideTheBuffer) {
    char small[4] = "xxx";
    CHECK_EQUAL(formatText(small, sizeof(small), "%*d", 100000, 1), (size_t)100000);
    CHECK_EQUAL(small, "   ");
}

// Digits past what fits in an int stop growing the width instead of overflowing it.
TEST(aWidthTooLongToCountStopsGrowing) {
    char small[4] = "xxx";
    CHECK_EQUAL(formatText(small, sizeof(small), "%99999999999d", 1), (size_t)INT32_MAX);
    CHECK_EQUAL(small, "   ");
}

TEST(theFormatsFieldsCombine) {
    CHECK_EQUAL(
        formatted("[%5u.%06u] %s: %s %d of %d, %#llx", 1u, 250u, "boot", "map", 3, 12, (unsigned long long)0x1000),
        "[    1.000250] boot: map 3 of 12, 0x1000");
}
