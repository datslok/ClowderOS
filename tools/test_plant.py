"""Tests of tools/plant.py, the planted-bug runner. The build and the test run are fakes, so nothing compiles.

Run from the repo root: python -I tools/test_plant.py (docs/architecture/plant.md)
"""

import contextlib
import io
import sys
import tempfile
import unittest
import unittest.mock
from pathlib import Path

TOOLS_FOLDER = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS_FOLDER))

import plant  # noqa: E402

SOURCE = "int add(int a, int b) {\n    int sum = a + b;\n\n    return sum;\n}\n"

PLANTS = """# Plants of add.c
file: src/add.c
tests: addAdds

== sum off by one
--- old
    int sum = a + b;
--- new
    int sum = a + b + 1;

== no return
tests: addReturns other
--- old

    return sum;
--- new
"""


class Parse(unittest.TestCase):
    # The header's file and tests are each plant's unless it names its own; code is kept as written, blank lines
    # inside it too, and the blank lines between plants are dropped.
    def test_defaults_and_code(self):
        plants = plant.parse_plants(PLANTS)
        self.assertEqual([p.name for p in plants], ["sum off by one", "no return"])
        self.assertEqual(plants[0].file, "src/add.c")
        self.assertEqual(plants[0].tests, ["addAdds"])
        self.assertEqual(plants[0].old, "    int sum = a + b;\n")
        self.assertEqual(plants[0].new, "    int sum = a + b + 1;\n")
        self.assertEqual(plants[1].tests, ["addReturns", "other"])
        self.assertEqual(plants[1].old, "\n    return sum;\n")
        self.assertEqual(plants[1].new, "")

    # A line starting with # inside the code is code (a C #if), not a comment.
    def test_hash_in_code(self):
        plants = plant.parse_plants("file: a.c\n== p\n--- old\n#if X\n--- new\n#if Y\n")
        self.assertEqual((plants[0].old, plants[0].new), ("#if X\n", "#if Y\n"))

    # A plant lacking a file, its old code or its name is refused with the line's number.
    def test_refused(self):
        for text in ["== p\n--- old\nx\n--- new\n", "file: a.c\n== p\n--- new\nx\n", "file: a.c\n--- old\nx\n",
                     "file: a.c\n== p\nsize: 3\n--- old\nx\n", "file: a.c\n== p\n--- old\n--- new\nx\n"]:
            with self.assertRaises(plant.PlantError, msg=text):
                plant.parse_plants(text)


class Replace(unittest.TestCase):
    # Old code matches whole lines only, exactly once: a line inside a longer line is no match.
    def test_whole_lines(self):
        self.assertEqual(plant.planted("a;\nb;\n", "b;\n", "c;\n"), "a;\nc;\n")
        self.assertEqual(plant.planted("b;\na;\n", "b;\n", ""), "a;\n")
        self.assertIsNone(plant.planted("ab;\n", "b;\n", ""))
        self.assertIsNone(plant.planted("b;\nb;\n", "b;\n", ""))
        self.assertIsNone(plant.planted("a;\n", "b;\n", ""))


# A fake build and test run: the build fails as `errors` says for a source holding a key; the tests fail while
# the source differs from SOURCE, or hang for a source holding "hang".
class Fakes:
    def __init__(self, root, errors=None, baseline_fails=False):
        self.root, self.errors, self.baseline_fails = root, errors or {}, baseline_fails
        self.builds, self.runs = [], []

    def build(self, relaxed):
        text = (self.root / "src/add.c").read_text(encoding="utf-8")
        self.builds.append(relaxed)
        for key, error in self.errors.items():
            if key in text and not (relaxed and "-Wunused" in error):
                return False, f"src/add.c:2:9: error: {error}\n"
        return True, ""

    def run_tests(self, tests):
        text = (self.root / "src/add.c").read_text(encoding="utf-8")
        self.runs.append(tests)
        if "hang" in text:
            return None, ""
        if text != SOURCE or self.baseline_fails:
            return 1, "FAILED addAdds: 4 != 3\n"
        return 0, "all passed\n"


class Run(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)
        (self.root / "src").mkdir()
        self.source = self.root / "src/add.c"
        self.source.write_bytes(SOURCE.encode())

    def run_plants(self, text, fakes=None, only=()):
        fakes = fakes or Fakes(self.root)
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            code = plant.run(self.root, plant.parse_plants(text), only, fakes.build, fakes.run_tests)
        return code, output.getvalue(), fakes

    def assertRestored(self):
        self.assertEqual(self.source.read_bytes(), SOURCE.encode())
        self.assertFalse((self.root / plant.BACKUP).exists())

    # Each plant is caught or missed by its tests; the file is restored and built once more as it was.
    def test_caught_and_missed(self):
        missed = "== missed\n--- old\n    int sum = a + b;\n--- new\n    int sum = a + b;\n"
        code, output, fakes = self.run_plants(PLANTS + "\n" + missed)
        self.assertIn("CAUGHT: sum off by one ['FAILED addAdds: 4 != 3']", output)
        self.assertIn("CAUGHT: no return", output)
        self.assertIn("MISSED: missed", output)
        self.assertIn("2 caught, 1 missed", output)
        self.assertEqual(code, 1)
        self.assertEqual(fakes.runs[0], ["addAdds", "addReturns", "other"])
        self.assertEqual(fakes.runs[1], ["addAdds"])
        self.assertEqual(fakes.builds[-1], False)
        self.assertRestored()

    # Every plant caught: exit code 0.
    def test_all_caught(self):
        code, output, _ = self.run_plants(PLANTS)
        self.assertEqual(code, 0, output)

    # A test that hangs is stopped and the plant counts as caught.
    def test_hung(self):
        code, output, _ = self.run_plants("file: src/add.c\n== h\n--- old\n    return sum;\n--- new\n    hang;\n")
        self.assertIn("CAUGHT (hung): h", output)
        self.assertEqual(code, 0)
        self.assertRestored()

    # A build failing only for an unused name is built again with unused names as warnings, and tested.
    def test_unused_relaxed(self):
        fakes = Fakes(self.root, errors={"+ 1": "unused variable 'b' [-Werror,-Wunused-variable]"})
        code, output, fakes = self.run_plants(PLANTS, fakes, only=["sum off by one"])
        self.assertIn("CAUGHT: sum off by one", output)
        self.assertEqual(fakes.builds, [False, False, True, False])
        self.assertRestored()

    # Any other build failure is reported and the old program is never run.
    def test_build_failed(self):
        fakes = Fakes(self.root, errors={"+ 1": "expected ';' after expression"})
        code, output, fakes = self.run_plants(PLANTS, fakes, only=["sum off by one"])
        self.assertIn("BUILD FAILED: sum off by one", output)
        self.assertIn("expected ';'", output)
        self.assertEqual(fakes.runs, [["addAdds"]])
        self.assertEqual(code, 1)
        self.assertRestored()

    # Old code found zero times or twice is a bad plant: nothing is built or run for it.
    def test_bad_plant(self):
        code, output, fakes = self.run_plants("file: src/add.c\n== b\n--- old\n    nothing;\n--- new\n")
        self.assertIn("BAD PLANT (0 matches): b", output)
        self.assertEqual(code, 1)
        self.assertEqual(len(fakes.runs), 1)

    # Only the plants named run.
    def test_only(self):
        _, output, _ = self.run_plants(PLANTS, only=["no return"])
        self.assertNotIn("sum off by one", output)
        self.assertIn("CAUGHT: no return", output)

    # A name matching no plant is refused before anything runs.
    def test_unknown_name(self):
        with self.assertRaises(plant.PlantError):
            self.run_plants(PLANTS, only=["no such plant"])

    # Tests failing before any plant would make every plant look caught: the run stops, nothing planted.
    def test_baseline_fails(self):
        code, output, fakes = self.run_plants(PLANTS, Fakes(self.root, baseline_fails=True))
        self.assertIn("fail without any plant", output)
        self.assertEqual(code, 1)
        self.assertEqual(len(fakes.runs), 1)
        self.assertRestored()

    # A backup left by a run cut short stops the next run; --restore puts it back and removes it.
    def test_leftover_backup(self):
        backup = self.root / plant.BACKUP / "src/add.c"
        backup.parent.mkdir(parents=True)
        backup.write_bytes(SOURCE.encode())
        self.source.write_bytes(b"planted\n")
        code, output, fakes = self.run_plants(PLANTS)
        self.assertIn("--restore", output)
        self.assertEqual(code, 1)
        self.assertEqual(fakes.runs, [])
        self.assertEqual(self.source.read_bytes(), b"planted\n")
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(plant.restore_backup(self.root), 0)
        self.assertRestored()

    # The backup holds the original while a plant is in, so a killed run loses nothing.
    def test_backup_while_planted(self):
        seen = []

        def run_tests(tests):
            if self.source.read_bytes() == SOURCE.encode():
                return 0, ""
            seen.append((self.root / plant.BACKUP / "src/add.c").read_bytes())
            return 1, ""

        with contextlib.redirect_stdout(io.StringIO()):
            plant.run(self.root, plant.parse_plants(PLANTS), [], lambda relaxed: (True, ""), run_tests)
        self.assertEqual(seen, [SOURCE.encode()] * 2)
        self.assertRestored()

    # Each plant's file is put back before the next plant, so a plant in another file is tested alone.
    def test_one_plant_at_a_time(self):
        other = self.root / "src/mul.c"
        other.write_bytes(b"int mul;\n")
        seen = []

        def run_tests(tests):
            seen.append((self.source.read_bytes() != SOURCE.encode(), other.read_bytes() != b"int mul;\n"))
            return 1 if any(seen[-1]) else 0, ""

        two = PLANTS + "\n== in mul\nfile: src/mul.c\n--- old\nint mul;\n--- new\nint mul = 1;\n"
        with contextlib.redirect_stdout(io.StringIO()):
            plant.run(self.root, plant.parse_plants(two), [], lambda relaxed: (True, ""), run_tests)
        self.assertEqual(seen, [(False, False), (True, False), (True, False), (False, True)])
        self.assertRestored()

    # A file Windows holds locked is written again after a pause, until it goes.
    def test_locked_file_retried(self):
        sleeps = []
        real_write = Path.write_bytes
        failures = [PermissionError("locked"), PermissionError("locked")]

        def write_bytes(path, data):
            if failures:
                raise failures.pop()
            return real_write(path, data)

        with unittest.mock.patch.object(Path, "write_bytes", write_bytes):
            plant.write_file(self.source, b"new\n", sleep=sleeps.append)
        self.assertEqual(self.source.read_bytes(), b"new\n")
        self.assertEqual(len(sleeps), 2)

    # A file still locked after every try raises, never passes silently.
    def test_locked_file_gives_up(self):
        def write_bytes(path, data):
            raise PermissionError("locked")

        with unittest.mock.patch.object(Path, "write_bytes", write_bytes):
            with self.assertRaises(PermissionError):
                plant.write_file(self.source, b"new\n", sleep=lambda seconds: None)

    # The end check names a file differing from its original and keeps the backup.
    def test_end_check(self):
        (self.root / plant.BACKUP / "src").mkdir(parents=True)
        (self.root / plant.BACKUP / "src/add.c").write_bytes(SOURCE.encode())
        self.source.write_bytes(b"planted\n")
        self.assertEqual(plant.not_restored(self.root, {"src/add.c": SOURCE.encode()}), ["src/add.c"])
        self.source.write_bytes(SOURCE.encode())
        self.assertEqual(plant.not_restored(self.root, {"src/add.c": SOURCE.encode()}), [])


if __name__ == "__main__":
    unittest.main()
