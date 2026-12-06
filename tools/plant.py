"""Plants bugs on purpose and checks that the tests catch each one (docs/architecture/plant.md).

Run from the repo root: python -I tools/plant.py <plants file> [plant names], or --restore after a run cut short.
Each plant swaps whole lines of one file, builds the tests, runs the named ones and puts the file back.
"""

import os
import shutil
import subprocess
import sys
import time
from dataclasses import dataclass, field
from pathlib import Path

# python -I leaves the script's folder off the path; the MSYS2 finder lives beside it.
sys.path.insert(0, str(Path(__file__).resolve().parent))
import msys  # noqa: E402

# Each planted file's original, kept on disk while it is planted, so a killed run loses nothing.
BACKUP = Path("build/plant-backup")

# The unit tests' program and how long its run may take before it counts as hung.
TESTS_PROGRAM = Path("build/tests.exe")
TEST_TIMEOUT_S = 180

# A plant dropping a name's last use fails -Werror (docs/MISTAKES.md, 37 times): rebuilt with unused names as
# warnings. -Wunused is a group (variables, functions, set but unused); parameters are -Wextra's.
RELAXED_WARNINGS = "WARNINGS=-Wall -Wextra -Werror -Wno-error=unused -Wno-error=unused-parameter"

# A locked file (a hung test just killed) is written again after a pause, this many times.
WRITE_TRIES = 20
WRITE_PAUSE_S = 0.5


class PlantError(Exception):
    pass


@dataclass
class Plant:
    name: str
    file: str
    tests: list = field(default_factory=list)
    old: str = ""
    new: str = ""


# The plants file: header lines (file:, tests:) give every plant's defaults; "== name" starts a plant, which may
# name its own; "--- old" and "--- new" start its code, kept verbatim as whole lines. Outside code, blank lines and
# lines starting with # are skipped; blank lines ending a code block are dropped, so plants can be spaced.
def parse_plants(text):
    defaults = {"file": "", "tests": []}
    plants = []
    current, block = None, None
    for number, line in enumerate(text.splitlines(), start=1):
        if line.startswith("== "):
            finish(plants, current, number)
            block = None
            current = Plant(name=line[3:].strip(), file=defaults["file"], tests=list(defaults["tests"]))
            current.lines = {"old": None, "new": None}
        elif line in ("--- old", "--- new"):
            if current is None:
                raise PlantError(f"line {number}: code before any '== name'")
            block = line[4:]
            current.lines[block] = []
        elif block is not None:
            current.lines[block].append(line)
        elif line.strip() == "" or line.startswith("#"):
            continue
        else:
            key, _, value = line.partition(":")
            if key not in defaults or not _:
                raise PlantError(f"line {number}: not 'file:', 'tests:', '== name' or code: {line!r}")
            target = defaults if current is None else current.__dict__
            target[key] = value.split() if key == "tests" else value.strip()
    finish(plants, current, len(text.splitlines()) + 1)
    return plants


# Ends the plant being read: its code blocks joined, checked, added to the list.
def finish(plants, current, number):
    if current is None:
        return
    for block, lines in current.lines.items():
        while lines and lines[-1].strip() == "":
            lines.pop()
        setattr(current, block, "".join(line + "\n" for line in lines or []))
    del current.lines
    if not current.name or not current.file or not current.old:
        raise PlantError(f"plant before line {number} lacks a name, a file or its old code: {current.name!r}")
    plants.append(current)


# How often old's whole lines are found in the text. Matches may share a line break, so str.count would miss
# the second of two neighbours.
def matches(text, old):
    lined, wanted = "\n" + text, "\n" + old
    return sum(lined.startswith(wanted, start) for start in range(len(lined)) if lined[start] == "\n")


# The text with old's whole lines swapped for new, or None unless old is found exactly once.
def planted(text, old, new):
    if matches(text, old) != 1:
        return None
    return ("\n" + text).replace("\n" + old, "\n" + new)[1:]


# Writes a file (a fresh time, so make rebuilds it), again after a pause while Windows holds it locked.
def write_file(path, data, sleep=time.sleep):
    for attempt in range(WRITE_TRIES):
        try:
            path.write_bytes(data)
            return
        except PermissionError:
            if attempt == WRITE_TRIES - 1:
                raise
            sleep(WRITE_PAUSE_S)


# The files whose bytes differ from their originals.
def not_restored(root, originals):
    return [path for path, data in originals.items() if (root / path).read_bytes() != data]


# Puts back every file a run cut short left in the backup, checks them, removes the backup.
def restore_backup(root):
    backup = root / BACKUP
    originals = {file.relative_to(backup).as_posix(): file.read_bytes() for file in backup.rglob("*") if file.is_file()}
    for path, data in originals.items():
        write_file(root / path, data)
    left = not_restored(root, originals)
    if left:
        print(f"NOT RESTORED: {left}; the originals stay in {BACKUP.as_posix()}/")
        return 1
    shutil.rmtree(backup)
    print(f"restored {len(originals)} file(s) from {BACKUP.as_posix()}/")
    return 0


# The failing lines of a test run, or the errors of a build, for the report.
def failures(output, marker):
    return [line for line in output.splitlines() if marker in line][:3]


# Builds with the plant in; a build failing only for unused names is built again with them as warnings.
def build_planted(build):
    built, output = build(False)
    errors = failures(output, "error:")
    if not built and errors and all("-Wunused" in line for line in output.splitlines() if "error:" in line):
        built, output = build(True)
    return built, output


# Tries one plant, its file holding the original; returns its verdict and prints it.
def try_plant(root, plant, original, build, run_tests):
    text = planted(original.decode("utf-8"), plant.old, plant.new)
    if text is None:
        count = matches(original.decode("utf-8"), plant.old)
        print(f"BAD PLANT ({count} matches): {plant.name}", flush=True)
        return "bad"
    write_file(root / plant.file, text.encode("utf-8"))
    try:
        built, output = build_planted(build)
        if not built:
            print(f"BUILD FAILED: {plant.name} {failures(output, 'error:')}", flush=True)
            return "build failed"
        code, output = run_tests(plant.tests)
        if code is None:
            print(f"CAUGHT (hung): {plant.name}", flush=True)
            return "caught"
        verdict = "caught" if code != 0 else "missed"
        print(f"{verdict.upper()}: {plant.name} {failures(output, 'FAILED')}", flush=True)
        return verdict
    finally:
        write_file(root / plant.file, original)


# Runs the plants (those named in `only`, else all) and returns the exit code: 0 when every plant was caught.
def run(root, plants, only, build, run_tests):
    unknown = set(only) - {plant.name for plant in plants}
    if unknown:
        raise PlantError(f"no plant named {sorted(unknown)}")
    if (root / BACKUP).exists():
        print(f"A run was cut short: its originals are in {BACKUP.as_posix()}/. "
              f"Put them back first: python -I tools/plant.py --restore")
        return 1
    chosen = [plant for plant in plants if not only or plant.name in only]
    built, output = build(False)
    if not built:
        print(f"The build fails without any plant: {failures(output, 'error:')}")
        return 1
    # A plant naming no tests runs them all, so the check before any plant does too.
    named = all(plant.tests for plant in chosen)
    code, output = run_tests(sorted({test for plant in chosen for test in plant.tests}) if named else [])
    if code != 0:
        print(f"The tests fail without any plant, so no plant can be judged: {failures(output, 'FAILED')}")
        return 1
    originals = {plant.file: (root / plant.file).read_bytes() for plant in chosen}
    for path, data in originals.items():
        (root / BACKUP / path).parent.mkdir(parents=True, exist_ok=True)
        (root / BACKUP / path).write_bytes(data)
    verdicts = []
    try:
        for plant in chosen:
            verdicts.append(try_plant(root, plant, originals[plant.file], build, run_tests))
    finally:
        for path, data in originals.items():
            write_file(root / path, data)
        left = not_restored(root, originals)
        if left:
            print(f"NOT RESTORED: {left}; the originals stay in {BACKUP.as_posix()}/")
        else:
            shutil.rmtree(root / BACKUP)
        rebuilt, output = build(False)
        if not rebuilt:
            print(f"The build after restoring fails: {failures(output, 'error:')}")
    counts = {verdict: verdicts.count(verdict) for verdict in ["caught", "missed", "bad", "build failed"]}
    print(", ".join(f"{count} {verdict}" for verdict, count in counts.items()))
    return 0 if counts["caught"] == len(chosen) and not left and rebuilt else 1


# The real build: make builds the tests' program, MSYS2's tools first on PATH (CLAUDE.md, Build and test).
def make_build(root):
    env = dict(os.environ)
    env["PATH"] = os.pathsep.join([str(msys.MSYS_BIN), str(msys.MSYS_BIN.parent.parent / "usr/bin"), env["PATH"]])
    make = msys.program("make") or "make"

    def build(relaxed):
        command = [make, "-j16", *([RELAXED_WARNINGS] if relaxed else []), TESTS_PROGRAM.as_posix()]
        done = subprocess.run(command, cwd=root, env=env, capture_output=True, text=True)
        return done.returncode == 0, done.stdout + done.stderr

    return build


# The real test run, by absolute path (Windows cannot start a relative one with forward slashes); None when hung.
def program_tests(root):
    def run_tests(tests):
        try:
            done = subprocess.run([str(root / TESTS_PROGRAM), *tests], cwd=root, capture_output=True, text=True,
                                  timeout=TEST_TIMEOUT_S)
        except subprocess.TimeoutExpired:
            return None, ""
        return done.returncode, done.stdout + done.stderr

    return run_tests


def main(arguments):
    root = Path.cwd()
    if arguments == ["--restore"]:
        return restore_backup(root)
    if not arguments:
        print(__doc__)
        return 2
    try:
        plants = parse_plants(Path(arguments[0]).read_text(encoding="utf-8"))
        return run(root, plants, arguments[1:], make_build(root), program_tests(root))
    except PlantError as error:
        print(f"plants: {error}")
        return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
