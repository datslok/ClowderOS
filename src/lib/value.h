// A setting's value read as Linux reads it (lib/kstrtox.c, lib/cmdline.c; docs/research/SETTINGS.md), from text of a
// given length, which need not end in '\0'. Each returns 0, or -EINVAL for text that is not the value and -ERANGE
// for one past 64 bits; on an error the result is left alone, so a setting keeps its default.
#pragma once

#include <stddef.h>
#include <stdint.h>

// kstrtobool: the first character decides, 'y' 't' '1' 'e' true and 'n' 'f' '0' 'd' false (any case), or "on" and
// "off"; the rest is not read.
int valueParseBool(const char *text, size_t length, bool *value);

// kstrtoll and kstrtoull with base 0: "0x" and a hex digit for hex, a leading 0 for octal, else decimal; a sign
// ('-' only when signed); one trailing newline allowed.
int valueParseSigned(const char *text, size_t length, int64_t *value);
int valueParseUnsigned(const char *text, size_t length, uint64_t *value);

// memparse: an unsigned number, then perhaps one of K M G T P E (any case), each 1024 times the one before.
int valueParseSize(const char *text, size_t length, uint64_t *value);

// The text is exactly word (a handler's word, as Linux's strcmp on one of mce='s or hpet='s comma-separated words).
bool valueIs(const char *text, size_t length, const char *word);

typedef int (*ValueWordTaker)(void *context, const char *word, size_t length);

// Each comma-separated word of the value through take, empty ones too, as Linux's strsep(&str, ",") loops; the first
// refusal ends it and is returned. No value (nullptr, a bare name) is -EINVAL.
int valueEachWord(const char *value, size_t length, ValueWordTaker take, void *context);
