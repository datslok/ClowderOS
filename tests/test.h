#pragma once

#include <stddef.h>
#include <stdint.h>

// Our own small test framework (docs/architecture/tests.md): tests register themselves, CHECK keeps going after a
// failure, REQUIRE stops the test, and a failed comparison prints both values.

typedef void (*TestFunction)(void);

struct Test {
    const char *name;
    TestFunction function;
    const char *file;
    int line;
};

// Text that grows as it is written to: a test's failure messages, a value's printed form.
struct TestText {
    char *characters;
    size_t length;
};

// realloc that stops the test program when memory runs out.
void *testGrow(void *memory, size_t size);

[[gnu::format(printf, 2, 3)]] void testTextAppend(struct TestText *text, const char *format, ...);
void testTextFree(struct TestText *text);

// What one test run produced: its failures, one "file:line: message" line each.
struct TestOutcome {
    int failureCount;
    struct TestText messages;
};

// A value a check compares, whatever its C type. Integers of every width and sign are held as sign and magnitude, so
// -1 never equals 4294967295; reals compare exactly, with an integer by its value; text is compared as text, not as
// an address.
enum TestValueKind { TEST_VALUE_INTEGER, TEST_VALUE_REAL, TEST_VALUE_TEXT, TEST_VALUE_POINTER };
enum TestIntegerLook { TEST_LOOK_NUMBER, TEST_LOOK_BOOL, TEST_LOOK_CHARACTER };

struct TestValue {
    enum TestValueKind kind;
    enum TestIntegerLook look;
    bool negative;
    uintmax_t magnitude;
    double real;
    const char *text;
    const void *pointer;
};

void testRegister(const char *name, TestFunction function, const char *file, int line);

// Every registered test, in the order registered (no fixed order across files).
struct Test *testAll(int *count);

// Runs one test and fills its outcome. Tests of the framework call it too, on bodies meant to fail.
void testRun(const struct Test *test, struct TestOutcome *outcome);
void testOutcomeFree(struct TestOutcome *outcome);

// Whether a test runs: when nothing was asked for, or when its name contains one of the asked-for parts.
bool testIsWanted(const char *name, int wantedCount, char **wanted);

bool testCheck(bool condition, const char *expression, const char *file, int line);
bool testCheckEqual(struct TestValue actual, struct TestValue expected, const char *expression, const char *file,
                    int line);

// Stops the running test: a failed REQUIRE jumps back to testRun.
[[noreturn]] void testStop(void);

struct TestValue testSigned(intmax_t value);
struct TestValue testUnsigned(uintmax_t value);
struct TestValue testBool(bool value);
struct TestValue testCharacter(char value);
struct TestValue testReal(double value);
struct TestValue testText(const char *value);
struct TestValue testPointer(const void *value);

// The value's TestValue, chosen by its C type. A type with no entry (a struct) does not compile.
#define TEST_VALUE(value)                                                                                              \
    _Generic((value),                                                                                                  \
        bool: testBool,                                                                                                \
        char: testCharacter,                                                                                           \
        signed char: testSigned,                                                                                       \
        short: testSigned,                                                                                             \
        int: testSigned,                                                                                               \
        long: testSigned,                                                                                              \
        long long: testSigned,                                                                                         \
        unsigned char: testUnsigned,                                                                                   \
        unsigned short: testUnsigned,                                                                                  \
        unsigned int: testUnsigned,                                                                                    \
        unsigned long: testUnsigned,                                                                                   \
        unsigned long long: testUnsigned,                                                                              \
        float: testReal,                                                                                               \
        double: testReal,                                                                                              \
        char *: testText,                                                                                              \
        const char *: testText,                                                                                        \
        default: testPointer)(value)

// A constructor runs before main, so each test is listed with no list to keep by hand (C has no global objects that
// construct themselves, as Ocelot's C++ tests use).
#define TEST(name)                                                                                                     \
    static void name(void);                                                                                            \
    [[gnu::constructor]] static void name##Register(void) {                                                            \
        testRegister(#name, name, __FILE__, __LINE__);                                                                 \
    }                                                                                                                  \
    static void name(void)

#define CHECK(condition) testCheck((condition), "CHECK(" #condition ")", __FILE__, __LINE__)

#define CHECK_EQUAL(actual, expected)                                                                                  \
    testCheckEqual(TEST_VALUE(actual), TEST_VALUE(expected), "CHECK_EQUAL(" #actual ", " #expected ")", __FILE__,      \
                   __LINE__)

#define REQUIRE(condition)                                                                                             \
    do {                                                                                                               \
        if (!CHECK(condition)) {                                                                                       \
            testStop();                                                                                                \
        }                                                                                                              \
    } while (false)

#define REQUIRE_EQUAL(actual, expected)                                                                                \
    do {                                                                                                               \
        if (!CHECK_EQUAL(actual, expected)) {                                                                          \
            testStop();                                                                                                \
        }                                                                                                              \
    } while (false)
