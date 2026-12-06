# The plant tool

Covers: `tools/plant.py`, `tools/test_plant.py`

A Python script that plants bugs on purpose, one at a time, and reports whether the unit tests catch each one (CLAUDE.md rule 5, `add-test` skill).

| Command | Does |
|---|---|
| `python -I tools/plant.py <plants file> [names]` | Tries every plant in the file, or only those named; exit code 0 when each was caught |
| `python -I tools/plant.py --restore` | Puts back the originals a run cut short left in `build/plant-backup/` |
| `python -I tools/test_plant.py` | Its tests, also run by `make test` |

Run from the repo root. It finds `make` itself (MSYS2's, CLAUDE.md), so it runs from PowerShell or Bash alike.

## The plants file

Plain text, so code is pasted exactly as it is in the file: no `\n` escapes to get wrong. Written with Write into the scratchpad for each feature; the plants themselves are not kept in the repo.

```
file: src/sched/fair.c
tests: aQueues utilEst

== util_est weight a half
--- old
static constexpr unsigned UTIL_EST_WEIGHT_SHIFT = 2;
--- new
static constexpr unsigned UTIL_EST_WEIGHT_SHIFT = 1;
```

- **The header** (`file:`, `tests:`) gives every plant its defaults; a plant may name its own between its `==` line and its code. `tests:` lists name prefixes passed to `build/tests.exe`; empty means every test.
- **Code is whole lines,** found exactly once, each line at a line's start: a plant changing part of a line gives the whole line. An empty `new` deletes the lines.
- Outside code, blank lines and lines starting with `#` are skipped; inside it, a `#` line is code (`#if`). Blank lines ending a code block are dropped, so plants can be spaced.

## How a run goes

- **First, without any plant:** the build and the named tests must pass, or every plant would look caught. A backup left by a run cut short stops the run here, until `--restore`.
- **The originals** of every file planted are copied to `build/plant-backup/` (ignored by git with `build/`), so a killed run loses nothing.
- **Each plant:** its old lines swapped for new; old found zero times or twice is `BAD PLANT` and nothing runs. The tests' program is built; a build failing only on `-Wunused` errors (a plant dropping a name's last use) is built again with `-Wno-error=unused -Wno-error=unused-parameter`. Any other failure is `BUILD FAILED`, and the old program never runs. Then the named tests: failing is `CAUGHT`, with their first failing lines; passing is `MISSED`; running past 180 s they are stopped and the plant is `CAUGHT (hung)`. The file is put back before the next plant, so each is tested alone.
- **Writes** give the file a fresh time, so make rebuilds it (a copy keeps the old time, and make would keep the planted object). A file Windows holds locked (just after a hung test is killed) is written again every 0.5 s, 20 times, then the error stops the run.
- **The end:** every file put back is compared with its original byte for byte. Only then is the backup deleted; a file differing is named as `NOT RESTORED` and the backup kept. A last build with the normal flags leaves no planted object behind. A line counts each verdict.

**Cost:** a build per plant, which compiles the one planted file and links, then the named tests. Nothing when not run.

**Not covered:** plants needing a boot test in QEMU; every plant so far was caught by the unit tests.

## Tests

`tools/test_plant.py` swaps the build and the test run for fakes over a small repo in a temporary folder: reading the plants file, whole-line matching (neighbouring matches, which `str.count` misses), each verdict, the unused-name rebuild, the check before any plant, the backup while planted and the refusal of a leftover one, a plant per file at a time, the locked-file retry and its limit, the end check.
