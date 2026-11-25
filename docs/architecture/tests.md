# The unit test framework

Covers: `tests/test.h`, `tests/test.c`, `tests/framework_test.c`, `.claude/skills/add-test/SKILL.md`

Our own small C framework, after Ocelot's C++ one, built into `build/tests.exe` by `make tests`. How to write a test: the `add-test` skill.

| Command | Does |
|---|---|
| `build/tests.exe` | Runs every test; prints each failed test with its messages, then `N tests passed` or `F of N tests failed` |
| `build/tests.exe page slab` | Runs the tests whose names contain `page` or `slab` |

Exit code 1 on any failure, and when no test matches the names given (a typo, not a pass); 2 when the test program itself breaks (out of memory, a check outside a test).

## Checks

| Check | On failure |
|---|---|
| `CHECK(condition)` | Records `file:line: CHECK(condition) failed`; the test goes on |
| `CHECK_EQUAL(actual, expected)` | Records both values: `... failed: 1 != 2`; the test goes on |
| `REQUIRE`, `REQUIRE_EQUAL` | As above, then stops the test (from a helper too) |

Linux's KUnit makes the same split: `EXPECT` goes on, `ASSERT` stops.

**Values** (`TEST_VALUE`, C's `_Generic` picking by type, as C has no templates):
- Integers of any width and sign are held as sign and magnitude, so `-1` never equals `4294967295` and `INT64_MIN` fits.
- `bool` prints `true`/`false`; `char` prints quoted (`'\n'`). A bare `'a'` or `1 > 2` is an `int` in C and prints as a number.
- `char *` and `const char *` compare as text (`strcmp`) and print quoted with `\n`, `\t`, `\"`, `\` and `\xHH` escapes, so a stray space shows; a null text prints `(null text)`.
- Anything else that converts to a pointer compares and prints as an address (`0x...`); a type that does not (a struct) does not compile.

## How it works

- **Registration:** `TEST(name)` defines the function and a `[[gnu::constructor]]` function that runs before `main` and adds it to a growing array. C has no self-constructing globals (Ocelot's C++ uses them); Clang's constructor attribute is the plainest stand-in.
- **Order:** constructors across files run in no fixed order, so `main` sorts by file and line: the same order every run.
- **Stopping:** `testRun` calls `setjmp`; a failed `REQUIRE` calls `testStop`, which `longjmp`s back (C has no exceptions; the Unity C framework does the same). The outcome lives in the caller's frame, so what was written before the jump survives it. Runs nest, so framework tests can run bodies meant to fail.
- **Messages** collect per test in a growing text, printed only when the test fails.
- **Cost:** grows with the tests run; none of it is in the kernel.

## Tests of the framework

`tests/framework_test.c` runs bodies meant to fail through `testRun` and checks what was recorded: passing checks record nothing; a failed `CHECK` goes on, `REQUIRE` stops (also from a helper); integers across signs and widths; text against a copy, with escapes and null; `bool`, `char` and pointers; the name filter.
