# Settings and the command line

Covers: `src/lib/command_line.c`, `src/lib/command_line.h`, `src/lib/value.c`, `src/lib/value.h`

How the kernel reads the command line Limine hands over: as Linux reads its own, word by word and value by value, so a line written for Linux means the same here. Why it is built so, with sources: `docs/research/SETTINGS.md`. The settings themselves, each in one named place (CLAUDE.md rule 9), come in the next stages (`ROADMAP.md`).

## The words

`commandLineNext(&line, &word)` in `src/lib/command_line.h` reads one word and moves past it; it points into the line and writes nothing, so the line stays as given for `/proc/cmdline`.

- **Split at white space** (C's `isspace`: space, tab, newline, vertical tab, form feed, carriage return), any run of it.
- **Name and value:** the first `=` after the word's first character splits them. `a=` has an empty value, `a` none (`value` is `nullptr`); `a=b=c` is `a` with `b=c`.
- **Quotes** protect white space: `param="spaces in here"` is one word, its value without the quotes. A quote is taken off a value's ends and a word's that starts with one, and stays anywhere else (`a"b c"d`). There is no escape; a quote never closed runs to the line's end.
- **`--`** bare ends the kernel's words: `commandLineNext` returns false and leaves `line` at what follows, init's arguments. `--=1` is an ordinary word.
- **Names:** `commandLineNameIs` compares exactly, case and all, but a dash and an underscore count as the same: `ignore-loglevel` is `ignore_loglevel`.
- `commandLineHas(line, word)`: whether a word without a value is on the line, whole: `test-exit2`, `no-test-exit` and `test-exit=0` are not `test-exit`; the boot tests' switches (`test-exit`) use it until they become settings.

## The values

`src/lib/value.h`, on text of a given length (a value inside the line ends in no `'\0'`). Each returns 0, `-EINVAL` for text that is not the value, or `-ERANGE` past 64 bits, and leaves the result alone on an error, so a setting keeps its default:

| Function | As Linux's | Takes |
|---|---|---|
| `valueParseBool` | `kstrtobool` | The first character: `y t 1 e` true, `n f 0 d` false, any case; or `on`, `off`. The rest is not read, so `yes` and `disable` work |
| `valueParseSigned`, `valueParseUnsigned` | `kstrtoll`, `kstrtoull`, base 0 | `0x` for hex, a leading `0` for octal (`08` is refused), else decimal; one sign (`-` only when signed); one trailing newline |
| `valueParseSize` | `memparse` | An unsigned number, then perhaps `K M G T P E` (any case), each 1024 times the one before: `64M` |

- **Sizes are stricter than `memparse`,** which leaves what follows to its caller, saturates a shift past 64 bits and wraps long digits: a size here is the whole value (`1MB` is refused), and one past 64 bits is `-ERANGE`.
- **`0x` without a hex digit** is octal 0 and an `x` to Linux, refused either way, so the digit is not looked at.

## Tests

- `tests/command_line_test.c`: white space, `=` (first, empty, none, a leading one), quotes (around a value, a word, inside a word, never closed, a lone one), `--` (bare, with a value, at the end), names (dashes, case, prefixes); `commandLineHas`'s whole words.
- `tests/value_test.c`: every boolean Linux takes and some it refuses, the length respected; each base, signs, the newline, malformed numbers, the exact 64-bit edges; each size suffix, malformed sizes, sizes past 64 bits.
