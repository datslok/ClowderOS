# Text formatting

Covers: `src/lib/format.c`, `src/lib/format.h`

The kernel's own `printf`: `formatText(buffer, size, format, ...)` and `formatTextList` with a `va_list`. It lives in `lib/`, so the Windows unit tests build and check it too (`tests/format_test.c`). Why our own and why this subset: `docs/research/LOGGING.md`.

## What it formats

| Part | Accepted | As |
|---|---|---|
| Conversions | `d i u o x X c s p %` | C's printf; `%p` is Linux's `%px`: 16 lowercase hex digits, no `0x` |
| Flags | `- 0 # +` and space | C's: `0` pads only without a precision; `#` puts `0x` before nonzero hex, makes octal start with 0 |
| Width, precision | digits or `*` | A negative `*` width aligns left, a negative `*` precision is none; digits past `INT32_MAX` stop growing |
| Lengths | `hh h l ll z` | `hh` and `h` cut the promoted `int` back; `z` reads a `size_t` (`%zd` a `ptrdiff_t`) |

- **No floats:** the kernel is built without SSE, and no kernel prints them.
- **A null string** prints `(null)`, as Linux's.
- **An unknown conversion** (`%q`, `%f`) prints as written and reads no argument, so a mistake shows in the log; a `%` at the end prints as itself.
- **`%.Ns`** reads at most N bytes, so the text need not end in `'\0'`.

## Bounds

- As C's `vsnprintf`: at most `size` bytes written, always ending in `'\0'` when `size` is above 0; the return value is the length the whole text needs, so `length >= size` means it was cut. With `size` 0 the buffer is not touched and may be `nullptr`.
- Padding is counted, not written, past the buffer's end: a huge width from data (`%*d`) costs only what fits.
- The format is checked by Clang at each call (`[[gnu::format(printf, ...)]]`), since a wrong argument type reads the wrong bytes.
