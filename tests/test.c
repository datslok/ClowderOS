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
static void *grow(void *memory, size_t size) {
    void *grown = realloc(memory, size);
    if (grown == nullptr) {
        fputs("tests: out of memory\n", stderr);
        exit(2);
    }
    return grown;
}

[[gnu::format(printf, 2, 3)]] static void textAppend(struct TestText *text, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    va_list measuring;
    va_copy(measuring, arguments);
    int added = vsnprintf(nullptr, 0, format, measuring);
    va_end(measuring);
    text->characters = grow(text->characters, text->length + (size_t)added + 1);
    vsnprintf(text->characters + text->length, (size_t)added + 1, format, arguments);
    text->length += (size_t)added;
    va_end(arguments);
}

void testRegister(const char *name, TestFunction function, const char *file, int line) {
    if (testCount == testCapacity) {
        testCapacity = testCapacity == 0 ? 64 : testCapacity * 2;
        tests = grow(tests, (size_t)testCapacity * sizeof(*tests));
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
    free(outcome->messages.characters);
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
    textAppend(&currentOutcome->messages, "%s:%d: %s\n", file, line, message);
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

struct TestValue testText(const char *value) {
    return (struct TestValue){.kind = TEST_VALUE_TEXT, .text = value};
}

struct TestValue testPointer(const void *value) {
    return (struct TestValue){.kind = TEST_VALUE_POINTER, .pointer = value};
}

static bool valuesEqual(struct TestValue actual, struct TestValue expected) {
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
    }
    return false;
}

// One character inside quotes, escaped so a stray space, newline or control byte is visible.
static void appendEscaped(struct TestText *text, unsigned char character, char quote) {
    if (character == '\n') {
        textAppend(text, "\\n");
    } else if (character == '\t') {
        textAppend(text, "\\t");
    } else if (character == '\\' || character == quote) {
        textAppend(text, "\\%c", character);
    } else if (character < 0x20 || character >= 0x7f) {
        textAppend(text, "\\x%02x", character);
    } else {
        textAppend(text, "%c", character);
    }
}

static void appendValue(struct TestText *text, struct TestValue value) {
    if (value.kind == TEST_VALUE_POINTER) {
        textAppend(text, "0x%" PRIxPTR, (uintptr_t)value.pointer);
    } else if (value.kind == TEST_VALUE_TEXT && value.text == nullptr) {
        textAppend(text, "(null text)");
    } else if (value.kind == TEST_VALUE_TEXT) {
        textAppend(text, "\"");
        for (const char *character = value.text; *character != '\0'; character++) {
            appendEscaped(text, (unsigned char)*character, '"');
        }
        textAppend(text, "\"");
    } else if (value.look == TEST_LOOK_BOOL) {
        textAppend(text, "%s", value.magnitude != 0 ? "true" : "false");
    } else if (value.look == TEST_LOOK_CHARACTER) {
        textAppend(text, "'");
        appendEscaped(text, (unsigned char)value.magnitude, '\'');
        textAppend(text, "'");
    } else {
        textAppend(text, "%s%" PRIuMAX, value.negative ? "-" : "", value.magnitude);
    }
}

bool testCheckEqual(struct TestValue actual, struct TestValue expected, const char *expression, const char *file,
                    int line) {
    if (valuesEqual(actual, expected)) {
        return true;
    }
    struct TestText values = {};
    appendValue(&values, actual);
    textAppend(&values, " != ");
    appendValue(&values, expected);
    recordFailure(file, line, "%s failed: %s", expression, values.characters);
    free(values.characters);
    return false;
}

// Files register in no fixed order, so tests run sorted by file and line: the same order every run.
static int compareTests(const void *left, const void *right) {
    const struct Test *a = left;
    const struct Test *b = right;
    int byFile = strcmp(a->file, b->file);
    return byFile != 0 ? byFile : a->line - b->line;
}

// tests.exe [name...]: runs every test, or those whose names contain one of the given parts. Exit code 1 on a failure,
// or when nothing matches (a typo, not a pass).
int main(int argumentCount, char **arguments) {
    int wantedCount = argumentCount - 1;
    char **wanted = arguments + 1;
    qsort(tests, (size_t)testCount, sizeof(*tests), compareTests);
    int ranCount = 0;
    int failedCount = 0;
    for (int index = 0; index < testCount; index++) {
        if (!testIsWanted(tests[index].name, wantedCount, wanted)) {
            continue;
        }
        struct TestOutcome outcome = {};
        testRun(&tests[index], &outcome);
        ranCount++;
        if (outcome.failureCount > 0) {
            failedCount++;
            printf("FAILED %s\n%s", tests[index].name, outcome.messages.characters);
        }
        testOutcomeFree(&outcome);
    }
    if (ranCount == 0) {
        puts("No test matches.");
        return 1;
    }
    if (failedCount > 0) {
        printf("%d of %d tests failed\n", failedCount, ranCount);
        return 1;
    }
    printf("%d tests passed\n", ranCount);
    return 0;
}
