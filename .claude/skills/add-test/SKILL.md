---
name: add-test
description: Use when writing a new unit test in tests/ (every feature gets its tests first), to create, run and see it fail correctly.
---

# Add a test

How the framework works: `docs/architecture/tests.md`.

1. **Before the code:** create `tests/<thing>_test.c` (or add to it), `#include "test.h"`, one `TEST(whatItShows) { ... }` per behaviour, named as a sentence in `camelCase` (`pageCountRoundsUp`). The makefile and the framework pick it up: no list, no makefile line.
2. **Checks:** `CHECK_EQUAL(actual, expected)` for values (integers, `bool`, `char`, text, pointers; both printed on failure), `CHECK(condition)` otherwise. `REQUIRE` and `REQUIRE_EQUAL` only where going on makes no sense (a null pointer about to be followed); they stop the test, from helpers too.
3. **Linux's behaviour:** a test of a system call, `/proc` or `/sys` checks Linux's numbers and error codes (`-ENOMEM`), from the man page or Linux's own tests, with the source in a comment.
4. **Deterministic:** no real time, no randomness without a fixed seed, no order between tests (each sets up what it needs). Time comes through the fake clock (CLAUDE.md rule 8).
   - **A busy PC never fails a boot test** (the user's rule, Dec 8, 2026): the host stops QEMU anywhere while its clock goes on, which only adds time. Check that something took at least so long, or happened at all; never "at most", "within" or a share of the whole. A wait's limit is there only to end a hang: seconds.
5. **Shared helpers** go in one `tests/<thing>_helpers.h`, never copied between test files. Before a test calls a function it hasn't used before, read that function's header comment.
6. **Trace it by hand before its first run:** each expected value followed through the code it calls, every step counted (a run before the one you mean, a thread's extra turn, a fake's answer). Three tests expected the wrong thing without it (`docs/MISTAKES.md`). Scheduler traps: a lone thread's yield keeps the core; `runQueueAdd` runs the new thread at once.
7. **While iterating:** `make tests` and `build/tests.exe <part of the name>`. The whole suite (`powershell -File tools/visible_tests.ps1`) only before committing.
8. **See it fail:** once it passes, plant bugs in the code it guards (flip a comparison, drop a term, skip a step) with `tools/plant.py`: a plain-text list written to the scratchpad, each plant built, tested and undone, unused names handled (`docs/architecture/plant.md`). A test no planted bug can fail is rewritten. Say in the reply which bugs it caught.
9. **Plants in tools' Python** (not built by make): a scratchpad script that writes the file back whatever happens; delete `__pycache__` and run Python with `-I -B`.
