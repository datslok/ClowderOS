#include "lib/value.h"

#include "lib/errno.h"

static char lower(char character) {
    return character >= 'A' && character <= 'Z' ? (char)(character - 'A' + 'a') : character;
}

int valueParseBool(const char *text, size_t length, bool *value) {
    if (length == 0) {
        return -EINVAL;
    }
    switch (lower(text[0])) {
    case 'y':
    case 't':
    case '1':
    case 'e':
        *value = true;
        return 0;
    case 'n':
    case 'f':
    case '0':
    case 'd':
        *value = false;
        return 0;
    case 'o':
        if (length >= 2 && lower(text[1]) == 'n') {
            *value = true;
            return 0;
        }
        if (length >= 2 && lower(text[1]) == 'f') {
            *value = false;
            return 0;
        }
        return -EINVAL;
    default:
        return -EINVAL;
    }
}

// A digit's value, or 16 for a character that is none.
static unsigned digitValue(char character) {
    if (character >= '0' && character <= '9') {
        return (unsigned)(character - '0');
    }
    char letter = lower(character);
    return letter >= 'a' && letter <= 'f' ? (unsigned)(letter - 'a' + 10) : 16;
}

// Linux's _parse_integer_fixup_radix for base 0. It takes "0x" as hex only with a hex digit after it, else as an
// octal 0 followed by an 'x'; both refuse the value, so the digit is not looked at here.
static unsigned baseOf(const char *text, size_t length, size_t *at) {
    if (*at < length && text[*at] == '0') {
        if (*at + 1 < length && lower(text[*at + 1]) == 'x') {
            *at += 2;
            return 16;
        }
        return 8;
    }
    return 10;
}

// The digits from *at on, in base; -EINVAL for none, -ERANGE past 64 bits (checked before what follows, as
// Linux's _kstrtoull).
static int parseDigits(const char *text, size_t length, size_t *at, uint64_t *value) {
    unsigned base = baseOf(text, length, at);
    size_t start = *at;
    uint64_t result = 0;
    bool overflow = false;
    for (; *at < length && digitValue(text[*at]) < base; (*at)++) {
        unsigned digit = digitValue(text[*at]);
        if (result > (UINT64_MAX - digit) / base) {
            overflow = true;
        }
        result = result * base + digit;
    }
    if (overflow) {
        return -ERANGE;
    }
    if (*at == start) {
        return -EINVAL;
    }
    *value = result;
    return 0;
}

// The digits and the rest: one newline at most, then the end.
static int parseWhole(const char *text, size_t length, size_t at, uint64_t *value) {
    uint64_t result;
    int error = parseDigits(text, length, &at, &result);
    if (error != 0) {
        return error;
    }
    if (at < length && text[at] == '\n') {
        at++;
    }
    if (at != length) {
        return -EINVAL;
    }
    *value = result;
    return 0;
}

int valueParseUnsigned(const char *text, size_t length, uint64_t *value) {
    size_t at = length > 0 && text[0] == '+' ? 1 : 0;
    return parseWhole(text, length, at, value);
}

// kstrtoll: '-' then digits without a sign of their own; the magnitude at most 2^63 below zero, 2^63 - 1 above.
int valueParseSigned(const char *text, size_t length, int64_t *value) {
    uint64_t magnitude;
    if (length > 0 && text[0] == '-') {
        int error = parseWhole(text, length, 1, &magnitude);
        if (error != 0) {
            return error;
        }
        if (magnitude > (uint64_t)INT64_MAX + 1) {
            return -ERANGE;
        }
        *value = magnitude == (uint64_t)INT64_MAX + 1 ? INT64_MIN : -(int64_t)magnitude;
        return 0;
    }
    int error = valueParseUnsigned(text, length, &magnitude);
    if (error != 0) {
        return error;
    }
    if (magnitude > (uint64_t)INT64_MAX) {
        return -ERANGE;
    }
    *value = (int64_t)magnitude;
    return 0;
}

// Each suffix's shift, in memparse's order.
static int suffixShift(char suffix) {
    switch (lower(suffix)) {
    case 'k':
        return 10;
    case 'm':
        return 20;
    case 'g':
        return 30;
    case 't':
        return 40;
    case 'p':
        return 50;
    case 'e':
        return 60;
    default:
        return -1;
    }
}

// Stricter than memparse, which leaves what follows to its caller, saturates a shift past 64 bits and wraps long
// digits: a size is the whole value, and one past 64 bits a mistake.
int valueParseSize(const char *text, size_t length, uint64_t *value) {
    size_t at = 0;
    uint64_t number;
    int error = parseDigits(text, length, &at, &number);
    if (error != 0) {
        return error;
    }
    int shift = 0;
    if (at < length) {
        shift = suffixShift(text[at]);
        if (shift < 0 || at + 1 != length) {
            return -EINVAL;
        }
    }
    if (shift > 0 && number > UINT64_MAX >> shift) {
        return -ERANGE;
    }
    *value = number << shift;
    return 0;
}

bool valueIs(const char *text, size_t length, const char *word) {
    size_t index = 0;
    while (index < length && word[index] != '\0' && text[index] == word[index]) {
        index++;
    }
    return index == length && word[index] == '\0';
}

int valueEachWord(const char *value, size_t length, ValueWordTaker take, void *context) {
    if (value == nullptr) {
        return -EINVAL;
    }
    size_t start = 0;
    for (size_t end = 0; end <= length; end++) {
        if (end < length && value[end] != ',') {
            continue;
        }
        int error = take(context, value + start, end - start);
        if (error != 0) {
            return error;
        }
        start = end + 1;
    }
    return 0;
}
