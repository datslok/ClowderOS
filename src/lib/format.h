// Text formatting: C's printf for the kernel, the subset Linux's vsnprintf and every kernel's own formatter keep
// (docs/research/LOGGING.md). Conversions d i u o x X c s p %; flags - 0 # + space; width and precision, also *;
// lengths hh h l ll z. No floats. %p is the raw address, as Linux's %px; an unknown conversion prints as written.
#pragma once

#include <stdarg.h>
#include <stddef.h>

// As C's vsnprintf: writes at most size bytes, always ending in '\0' when size is above 0, and returns the length the
// whole text needs, so a cut is seen when it is size or more.
[[gnu::format(printf, 3, 0)]] size_t formatTextList(char *buffer, size_t size, const char *format, va_list arguments);
[[gnu::format(printf, 3, 4)]] size_t formatText(char *buffer, size_t size, const char *format, ...);
