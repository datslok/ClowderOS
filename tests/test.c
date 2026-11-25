#include "test.h"

#include <inttypes.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Every registered test, in the order the constructors ran (no fixed order across files).
static struct Test *tests = nullptr;
static int testCount = 0;
static int testCapacity = 0;

// The running test's outcome and where a REQUIRE jumps to; a framework test running a body nests inside another.
static struct TestOutcome *currentOutcome = nullptr;
static jmp_buf *currentStop = nullptr;

// Out of memory in the test program is not a test failure to report: stop at once.
void *testGrow(void *memory, size_t size) {
    void *grown = realloc(memory, size);
    if (grown == nullptr) {
        fputs("tests: out of memory\n", stderr);
        exit(2);
    }
    return grown;
}

void testTextAppend(struct TestText *text, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    va_list measuring;
    va_copy(measuring, arguments);
    int added = vsnprintf(nullptr, 0, format, measuring);
    va_end(measuring);
    text->characters = testGrow(text->characters, text->length + (size_t)added + 1);
    vsnprintf(text->characters + text->length, (size_t)added + 1, format, arguments);
    text->length += (size_t)added;
    va_end(arguments);
}

void testTextFree(struct TestText *text) {
    free(text->characters);
    *text = (struct TestText){};
}

struct Test *testAll(int *count) {
    *count = testCount;
    return tests;
}

void testRegister(const char *name, TestFunction function, const char *file, int line) {
    if (testCount == testCapacity) {
        testCapacity = testCapacity == 0 ? 64 : testCapacity * 2;
        tests = testGrow(tests, (size_t)testCapacity * sizeof(*tests));
    }
    tests[testCount++] = (struct Test){.name = name, .function = function, .file = file, .line = line};
}

void testRun(const struct Test *test, struct TestOutcome *outcome) {
    struct TestOutcome *outerOutcome = currentOutcome;
    jmp_buf *outerStop = currentStop;
    jmp_buf stop;
    currentOutcome = outcome;
    currentStop = &stop;
    // The outcome lives in the caller's frame, not this one, so what the test wrote to it survives the longjmp.
    if (setjmp(stop) == 0) {
        test->function();
    }
    currentOutcome = outerOutcome;
    currentStop = outerStop;
}

void testOutcomeFree(struct TestOutcome *outcome) {
    testTextFree(&outcome->messages);
    *outcome = (struct TestOutcome){};
}

void testStop(void) {
    longjmp(*currentStop, 1);
}

bool testIsWanted(const char *name, int wantedCount, char **wanted) {
    if (wantedCount == 0) {
        return true;
    }
    for (int index = 0; index < wantedCount; index++) {
        if (strstr(name, wanted[index]) != nullptr) {
            return true;
        }
    }
    return false;
}

[[gnu::format(printf, 3, 4)]] static void recordFailure(const char *file, int line, const char *format, ...) {
    if (currentOutcome == nullptr) {
        fprintf(stderr, "%s:%d: a check ran outside a test\n", file, line);
        exit(2);
    }
    char message[512];
    va_list arguments;
    va_start(arguments, format);
    vsnprintf(message, sizeof(message), format, arguments);
    va_end(arguments);
    currentOutcome->failureCount++;
    testTextAppend(&currentOutcome->messages, "%s:%d: %s\n", file, line, message);
}

bool testCheck(bool condition, const char *expression, const char *file, int line) {
    if (!condition) {
        recordFailure(file, line, "%s failed", expression);
    }
    return condition;
}

struct TestValue testSigned(intmax_t value) {
    // The magnitude of INTMAX_MIN does not fit intmax_t, so it is taken in unsigned arithmetic.
    uintmax_t magnitude = value < 0 ? -(uintmax_t)value : (uintmax_t)value;
    return (struct TestValue){.kind = TEST_VALUE_INTEGER, .negative = value < 0, .magnitude = magnitude};
}

struct TestValue testUnsigned(uintmax_t value) {
    return (struct TestValue){.kind = TEST_VALUE_INTEGER, .magnitude = value};
}

struct TestValue testBool(bool value) {
    return (struct TestValue){.kind = TEST_VALUE_INTEGER, .look = TEST_LOOK_BOOL, .magnitude = value};
}

struct TestValue testCharacter(char value) {
    return (struct TestValue){
        .kind = TEST_VALUE_INTEGER, .look = TEST_LOOK_CHARACTER, .magnitude = (unsigned char)value};
}

struct TestValue testReal(double value) {
    return (struct TestValue){.kind = TEST_VALUE_REAL, .real = value};
}

struct TestValue testText(const char *value) {
    return (struct TestValue){.kind = TEST_VALUE_TEXT, .text = value};
}

struct TestValue testPointer(const void *value) {
    return (struct TestValue){.kind = TEST_VALUE_POINTER, .pointer = value};
}

// An integer as a real, so 2.0 equals 2. Exact for every integer up to 2^53, which is all a test compares.
static double asReal(struct TestValue value) {
    if (value.kind == TEST_VALUE_REAL) {
        return value.real;
    }
    return value.negative ? -(double)value.magnitude : (double)value.magnitude;
}

static bool valuesEqual(struct TestValue actual, struct TestValue expected) {
    bool anyReal = actual.kind == TEST_VALUE_REAL || expected.kind == TEST_VALUE_REAL;
    bool bothNumbers = (actual.kind == TEST_VALUE_REAL || actual.kind == TEST_VALUE_INTEGER) &&
                       (expected.kind == TEST_VALUE_REAL || expected.kind == TEST_VALUE_INTEGER);
    if (anyReal && bothNumbers) {
        return asReal(actual) == asReal(expected);
    }
    if (actual.kind != expected.kind) {
        return false;
    }
    switch (actual.kind) {
    case TEST_VALUE_INTEGER:
        return actual.negative == expected.negative && actual.magnitude == expected.magnitude;
    case TEST_VALUE_TEXT:
        if (actual.text == nullptr || expected.text == nullptr) {
            return actual.text == expected.text;
        }
        return strcmp(actual.text, expected.text) == 0;
    case TEST_VALUE_POINTER:
        return actual.pointer == expected.pointer;
    case TEST_VALUE_REAL:
        return actual.real == expected.real;
    }
    return false;
}

// One character inside quotes, escaped so a stray space, newline or control byte is visible.
static void appendEscaped(struct TestText *text, unsigned char character, char quote) {
    if (character == '\n') {
        testTextAppend(text, "\\n");
    } else if (character == '\t') {
        testTextAppend(text, "\\t");
    } else if (character == '\\' || character == quote) {
        testTextAppend(text, "\\%c", character);
    } else if (character < 0x20 || character >= 0x7f) {
        testTextAppend(text, "\\x%02x", character);
    } else {
        testTextAppend(text, "%c", character);
    }
}

static void appendValue(struct TestText *text, struct TestValue value) {
    if (value.kind == TEST_VALUE_REAL) {
        // 17 significant digits tell any two doubles apart: 0.1 + 0.2 prints as 0.30000000000000004, not 0.3.
        testTextAppend(text, "%.17g", value.real);
    } else if (value.kind == TEST_VALUE_POINTER) {
        testTextAppend(text, "0x%" PRIxPTR, (uintptr_t)value.pointer);
    } else if (value.kind == TEST_VALUE_TEXT && value.text == nullptr) {
        testTextAppend(text, "(null text)");
    } else if (value.kind == TEST_VALUE_TEXT) {
        testTextAppend(text, "\"");
        for (const char *character = value.text; *character != '\0'; character++) {
            appendEscaped(text, (unsigned char)*character, '"');
        }
        testTextAppend(text, "\"");
    } else if (value.look == TEST_LOOK_BOOL) {
        testTextAppend(text, "%s", value.magnitude != 0 ? "true" : "false");
    } else if (value.look == TEST_LOOK_CHARACTER) {
        testTextAppend(text, "'");
        appendEscaped(text, (unsigned char)value.magnitude, '\'');
        testTextAppend(text, "'");
    } else {
        testTextAppend(text, "%s%" PRIuMAX, value.negative ? "-" : "", value.magnitude);
    }
}

bool testCheckEqual(struct TestValue actual, struct TestValue expected, const char *expression, const char *file,
                    int line) {
    if (valuesEqual(actual, expected)) {
        return true;
    }
    struct TestText values = {};
    appendValue(&values, actual);
    testTextAppend(&values, " != ");
    appendValue(&values, expected);
    recordFailure(file, line, "%s failed: %s", expression, values.characters);
    testTextFree(&values);
    return false;
}
