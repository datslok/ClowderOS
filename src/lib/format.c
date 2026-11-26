#include "lib/format.h"

#include <stdint.h>

// Where the text goes: written while it fits, always counted, so the caller learns the length the whole text needs.
struct Output {
    char *buffer;
    size_t room; // bytes that may be written, the ending '\0' not counted
    size_t length;
};

enum Length { LENGTH_INT, LENGTH_CHAR, LENGTH_SHORT, LENGTH_LONG, LENGTH_LONG_LONG, LENGTH_SIZE };

// One conversion's fields, as C names them; a precision below 0 is none given.
struct Field {
    bool leftAlign;
    bool zeroPad;
    bool alternate;
    bool plusSign;
    bool spaceSign;
    size_t width;
    int precision;
    enum Length length;
};

// Widths and precisions stop growing here, so a long run of digits cannot overflow; Linux caps them lower still.
static constexpr int FIELD_MAX = INT32_MAX;
// The most digits a 64-bit number has: 22 in octal.
static constexpr size_t DIGITS_MAX = 22;
// Linux's %px: a pointer in 16 hex digits, the width of a 64-bit address.
static constexpr size_t POINTER_DIGITS = 16;

static void putText(struct Output *output, const char *text, size_t count) {
    for (size_t i = 0; i < count && output->length + i < output->room; i++) {
        output->buffer[output->length + i] = text[i];
    }
    output->length += count;
}

// Counted, then written only while room is left: a huge width from data costs nothing past the buffer.
static void putRepeated(struct Output *output, char character, size_t count) {
    for (size_t i = output->length; i < output->room && i < output->length + count; i++) {
        output->buffer[i] = character;
    }
    output->length += count;
}

static bool isDigit(char character) {
    return character >= '0' && character <= '9';
}

static int readNumber(const char **at) {
    int number = 0;
    for (; isDigit(**at); (*at)++) {
        int digit = **at - '0';
        number = number > (FIELD_MAX - digit) / 10 ? FIELD_MAX : number * 10 + digit;
    }
    return number;
}

static void readFlags(const char **at, struct Field *field) {
    for (;; (*at)++) {
        switch (**at) {
        case '-':
            field->leftAlign = true;
            break;
        case '0':
            field->zeroPad = true;
            break;
        case '#':
            field->alternate = true;
            break;
        case '+':
            field->plusSign = true;
            break;
        case ' ':
            field->spaceSign = true;
            break;
        default:
            return;
        }
    }
}

// A negative * width means left-aligned, as C says; its size is taken without negating INT_MIN.
static void readWidth(const char **at, struct Field *field, va_list *arguments) {
    if (**at != '*') {
        field->width = (size_t)readNumber(at);
        return;
    }
    (*at)++;
    int width = va_arg(*arguments, int);
    if (width < 0) {
        field->leftAlign = true;
        field->width = (size_t)0 - (size_t)width;
    } else {
        field->width = (size_t)width;
    }
}

// A negative * precision counts as none given, as C says: every use asks only whether it is below 0. A lone '.' is 0.
static void readPrecision(const char **at, struct Field *field, va_list *arguments) {
    if (**at != '.') {
        return;
    }
    (*at)++;
    if (**at == '*') {
        (*at)++;
        field->precision = va_arg(*arguments, int);
    } else {
        field->precision = readNumber(at);
    }
}

static void readLength(const char **at, struct Field *field) {
    switch (**at) {
    case 'h':
        (*at)++;
        field->length = LENGTH_SHORT;
        if (**at == 'h') {
            (*at)++;
            field->length = LENGTH_CHAR;
        }
        break;
    case 'l':
        (*at)++;
        field->length = LENGTH_LONG;
        if (**at == 'l') {
            (*at)++;
            field->length = LENGTH_LONG_LONG;
        }
        break;
    case 'z':
        (*at)++;
        field->length = LENGTH_SIZE;
        break;
    default:
        break;
    }
}

// hh and h arrive promoted to int and are cut back, as C says.
static long long readSigned(va_list *arguments, enum Length length) {
    switch (length) {
    case LENGTH_CHAR:
        return (signed char)va_arg(*arguments, int);
    case LENGTH_SHORT:
        return (short)va_arg(*arguments, int);
    case LENGTH_LONG:
        return va_arg(*arguments, long);
    case LENGTH_LONG_LONG:
        return va_arg(*arguments, long long);
    case LENGTH_SIZE:
        return va_arg(*arguments, ptrdiff_t);
    case LENGTH_INT:
        break;
    }
    return va_arg(*arguments, int);
}

static unsigned long long readUnsigned(va_list *arguments, enum Length length) {
    switch (length) {
    case LENGTH_CHAR:
        return (unsigned char)va_arg(*arguments, unsigned int);
    case LENGTH_SHORT:
        return (unsigned short)va_arg(*arguments, unsigned int);
    case LENGTH_LONG:
        return va_arg(*arguments, unsigned long);
    case LENGTH_LONG_LONG:
        return va_arg(*arguments, unsigned long long);
    case LENGTH_SIZE:
        return va_arg(*arguments, size_t);
    case LENGTH_INT:
        break;
    }
    return va_arg(*arguments, unsigned int);
}

// Text padded to the field's width, cut to its precision; only the bytes kept are read, so the text need not end.
static void putString(struct Output *output, const struct Field *field, const char *text) {
    if (text == nullptr) {
        text = "(null)";
    }
    size_t limit = field->precision < 0 ? SIZE_MAX : (size_t)field->precision;
    size_t count = 0;
    while (count < limit && text[count] != '\0') {
        count++;
    }
    size_t padding = field->width > count ? field->width - count : 0;
    if (!field->leftAlign) {
        putRepeated(output, ' ', padding);
    }
    putText(output, text, count);
    if (field->leftAlign) {
        putRepeated(output, ' ', padding);
    }
}

// C's rules: the precision is the least digits (zero with precision 0 is none), the 0 flag pads only when no
// precision is given, # puts 0x before nonzero hex and makes octal start with 0.
static void putNumber(struct Output *output, const struct Field *field, unsigned long long magnitude, bool negative,
                      unsigned base, bool upperCase) {
    const char *digitSet = upperCase ? "0123456789ABCDEF" : "0123456789abcdef";
    char digits[DIGITS_MAX];
    size_t digitCount = 0;
    for (; magnitude != 0; magnitude /= base) {
        digits[digitCount++] = digitSet[magnitude % base];
    }
    size_t precision = field->precision < 0 ? 1 : (size_t)field->precision;
    size_t zeros = precision > digitCount ? precision - digitCount : 0;

    char prefix[2];
    size_t prefixLength = 0;
    if (negative) {
        prefix[prefixLength++] = '-';
    } else if (field->plusSign) {
        prefix[prefixLength++] = '+';
    } else if (field->spaceSign) {
        prefix[prefixLength++] = ' ';
    }
    if (field->alternate && base == 16 && digitCount > 0) {
        prefix[prefixLength++] = '0';
        prefix[prefixLength++] = upperCase ? 'X' : 'x';
    }
    if (field->alternate && base == 8 && zeros == 0) {
        zeros = 1;
    }

    size_t total = prefixLength + zeros + digitCount;
    size_t padding = field->width > total ? field->width - total : 0;
    if (field->zeroPad && !field->leftAlign && field->precision < 0) {
        zeros += padding;
        padding = 0;
    }
    if (!field->leftAlign) {
        putRepeated(output, ' ', padding);
    }
    putText(output, prefix, prefixLength);
    putRepeated(output, '0', zeros);
    while (digitCount > 0) {
        putText(output, &digits[--digitCount], 1);
    }
    if (field->leftAlign) {
        putRepeated(output, ' ', padding);
    }
}

// One conversion, its fields already read; false when it is not one we know, so nothing was read or written.
static bool putConversion(struct Output *output, const struct Field *field, char conversion, va_list *arguments) {
    switch (conversion) {
    case 'd':
    case 'i': {
        long long value = readSigned(arguments, field->length);
        // Negated as unsigned, so the most negative value has a magnitude too.
        unsigned long long magnitude = value < 0 ? 0ULL - (unsigned long long)value : (unsigned long long)value;
        putNumber(output, field, magnitude, value < 0, 10, false);
        return true;
    }
    case 'u':
        putNumber(output, field, readUnsigned(arguments, field->length), false, 10, false);
        return true;
    case 'o':
        putNumber(output, field, readUnsigned(arguments, field->length), false, 8, false);
        return true;
    case 'x':
        putNumber(output, field, readUnsigned(arguments, field->length), false, 16, false);
        return true;
    case 'X':
        putNumber(output, field, readUnsigned(arguments, field->length), false, 16, true);
        return true;
    case 'p': {
        struct Field pointer = {.zeroPad = true, .width = POINTER_DIGITS, .precision = -1};
        putNumber(output, &pointer, (uintptr_t)va_arg(*arguments, void *), false, 16, false);
        return true;
    }
    case 'c': {
        char character = (char)va_arg(*arguments, int);
        struct Field one = *field;
        one.precision = 1;
        putString(output, &one, &character);
        return true;
    }
    case 's':
        putString(output, field, va_arg(*arguments, const char *));
        return true;
    case '%':
        putText(output, "%", 1);
        return true;
    default:
        return false;
    }
}

size_t formatTextList(char *buffer, size_t size, const char *format, va_list arguments) {
    struct Output output = {.buffer = buffer, .room = size > 0 ? size - 1 : 0, .length = 0};
    // A copy, so helpers can take its address: a va_list parameter may be an array turned pointer.
    va_list list;
    va_copy(list, arguments);
    const char *at = format;
    while (*at != '\0') {
        if (*at != '%') {
            putText(&output, at++, 1);
            continue;
        }
        const char *start = at++;
        struct Field field = {.precision = -1};
        readFlags(&at, &field);
        readWidth(&at, &field, &list);
        readPrecision(&at, &field, &list);
        readLength(&at, &field);
        if (*at == '\0') {
            putText(&output, start, (size_t)(at - start));
            break;
        }
        if (!putConversion(&output, &field, *at, &list)) {
            putText(&output, start, (size_t)(at - start) + 1);
        }
        at++;
    }
    va_end(list);
    if (size > 0) {
        buffer[output.length < output.room ? output.length : output.room] = '\0';
    }
    return output.length;
}

size_t formatText(char *buffer, size_t size, const char *format, ...) {
    va_list arguments;
    va_start(arguments, format);
    size_t length = formatTextList(buffer, size, format, arguments);
    va_end(arguments);
    return length;
}
