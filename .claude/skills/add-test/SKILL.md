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
5. **Shared helpers** go in one `tests/<thing>_helpers.h`, never copied between test files.
6. **While iterating:** `make tests` and `build/tests.exe <part of the name>`. The whole suite (`powershell -File tools/visible_tests.ps1`) only before committing.
7. **See it fail:** once it passes, plant a bug in the code it guards (flip a comparison, drop a term, skip a step), rebuild, watch the test fail with the expected values, then undo the bug by an edit (never `git checkout` a file holding other uncommitted work). A test no planted bug can fail is rewritten. Say in the reply which bug it caught.
8. **A plant dropping a name's last use** adds `(void)name;`, or `-Werror` fails the build and the old program "passes".
