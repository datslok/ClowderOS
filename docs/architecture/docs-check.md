# The docs check

Covers: `tools/docs_check.py`, `tools/test_docs_check.py`

A Python script, from Ocelot, that keeps the docs true and small, so the rules in `.claude/rules/docs.md` are checked rather than remembered. Python, not C in the test program: a docs-only change needs no build.

| Command | Does |
|---|---|
| `python -I tools/docs_check.py` | Every check; prints each problem as `docs: file:line: what`; exit code 1 on any. Run by `make test` |
| `python -I tools/docs_check.py --report` | Warnings for the end-of-phase docs review; never fails |
| `python -I tools/test_docs_check.py` | The check's own tests, also run by `make test` |

Every limit is a named constant at the top of the script.

## The checks

| Check | Fails when |
|---|---|
| Budgets | Root `CLAUDE.md` past 8 KB; a folder `CLAUDE.md`, rule or skill past 4 KB; `README.md`, an architecture or research file past 20 KB; the build log or one of its parts (`docs/buildlog/`) past 30 KB |
| Rule lines | A prose line past 400 characters in a file Claude reads as rules (`CLAUDE.md` files, rules, skills); tables and code blocks exempt |
| Roadmap steps | A `ROADMAP.md` step or substep past 120 characters of prose; code spans and link targets do not count |
| Status | `README.md`'s `**Status:**` line names another phase than `ROADMAP.md`'s (the highest each names), or either has no status line naming a phase |
| Make targets | A `make` command in a current doc's code (a code span or a fenced block) names a target the `Makefile` lacks (below) |
| Links | A Markdown link in any doc points to a repo file or folder that does not exist, in that exact case, or out of the repo (below) |
| Done phases | A current doc or code file names a phase the roadmap marks done as still to come, or waits for something to be built without naming the phase (below) |
| Paths | A path in backticks in a current doc does not exist (below) |
| Index | A doc under `docs/` is missing from `docs/INDEX.md` |
| Coverage | A code file (`.c`, `.h`, `.S`, `.ld`, `.py`, `.ps1`, `.md`) in `src/`, `tests/` or `tools/` is on no architecture file's `Covers:` line |
| Layers | A quoted `#include` in a `src/` `.c`, `.h` or `.S` comes from a higher layer or another folder of the same layer of `docs/LAYOUT.md`, uses `../`, or has no folder; or a `src/` folder is not in the table |
| Vendored headers | Limine's header (`<limine.h>`) is included outside `src/boot/`, or uACPI's (`<uacpi/...>`) outside `src/acpi/`, in either kind of include, any case: each sits behind our own interface so it can be swapped. Standard C headers in `src/` are stopped by the kernel build itself (`-nostdlibinc`) |
| Repeats | Twelve identical words in a row in two current docs (one fact with two homes) |

**Current docs** are the ones saying how things are now: `CLAUDE.md` files, rules, skills, `README.md`, `docs/INDEX.md`, `docs/LAYOUT.md` and architecture files. The roadmap, build log, research and the guide name what is planned or gone, so paths, repeats and the report skip them. Fenced code blocks are skipped everywhere but by the make targets check: they hold examples, not claims, but a command written there must still run. `build/`, `.git/` and `external/` (others' code) are never read.

## What counts as a path

A code span is a path when it names a repo file or folder: it has a `/`, or it is a bare name ending in one of the code extensions above or `.md`. Not paths: placeholders (`<name>`, so system headers are written `<stdint.h>`), wildcards, commands (spaces, leading `-`), the system's own paths (a leading `/`: `/proc`, `/dev/null`), Windows paths, home folders (`~/`), links and build outputs under `build/`.

- **Found** from the repo root, `src/` or the doc's own folder, with or without `.h` or `.c` (a module by its stem: `tests/progress`); a bare name anywhere in the repo.
- **Planned folders:** a folder in `docs/LAYOUT.md`'s table may be named before it exists, as `acpi/` or `src/acpi/`, as the layout is the plan for `src/`; a file inside it may not.

## Make targets

The makefile's targets are the names on its rule lines and its `.PHONY` line; on `.PHONY`, a variable set once to plain words (`BOOT_TESTS := boot-test ...`) stands for its words, as targets made in a loop are listed so; a line ending in a backslash goes on with the next, as make reads it. A rule named by another variable (`$(KERNEL)`) or a pattern (`%`) does not count, nor do recipes, comments, assignments or `-include`. A command is `make` as a word in code, then its words up to `|`, `;`, `&`, `)` or `>`; flags (`-B`), settings (`V=1`), numbers (`-j 8`) and placeholders (`<target>`) are not targets. Plain prose ("make sure") is never read.

## Links

Inline links and images (`[text](target)`, the target in `<>` when it has spaces) and reference definitions (`[name]: target`), outside code. A target is found as GitHub finds it: from the doc's own folder, or from the repo root with a leading `/`; its `#anchor` and `?query` dropped, `%20` decoded. The case must match, as GitHub's does, though Windows ignores it. Web links (any `scheme:`) and anchors within the doc are not checked. Every doc is read, history too: a broken link is broken anywhere.

## Done phases

A phase is done when its `ROADMAP.md` heading ends in `(done)` or `(done, <dates>)`. In current docs and the code in `src/`, `tests/` and `tools/` (not this check's own tests), a line outside code spans fails, once, when:

- a bracket names a done phase, in any case: `(phase 0)`, `(from phase 0 on)`; a plain mention (`phase 0 is done`) passes;
- future wording (`once built`, `not yet built`, `until it is built`, `until it exists`) names no phase, or only done ones. Naming the phase it waits for lets this check find it when that phase is done.

## Repeats

Shingling (Broder 1997, how search engines spot copied pages): each run of twelve lowercase words, punctuation and line breaks ignored, is a dictionary key. A run already seen in another doc is a repeat. The cost grows with the words read, not with pairs of docs. A repeat within one doc passes; each pair of docs is named once.

## The report

`--report` warns, in current docs, of:

- **Dates** (`2026-11-25`, `Nov 25`): history goes in the build log or roadmap; the user's choices keep theirs.
- **Timings** (`16 ms`, `60 fps`): if measured, the build log; a budget may stay.
- **Names the code no longer has:** a code span that looks like code (a capital past its first letter, an underscore, `::` or a call) whose parts are not names in `src/`, `tests/`, `tools/`, `Makefile` or `.clang-format`. A part of an underscored name counts (`RUN_WORDS`). Hex numbers in capitals (`BF`) are not names. Warned once per span in a doc. A rule may name what a later branch builds, or a convention (`camelCase`), which is why these are warnings.

## Tests

`tools/test_docs_check.py` (`unittest`): each test builds a small repo in a temporary folder and checks one rule, for both a problem and a pass. Planted bugs in the checks run the tests with `-B` after deleting Python's `__pycache__` folder in `tools/`: a plant of the same size written in the same second looks unchanged to Python's bytecode cache.
