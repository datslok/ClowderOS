"""Tests of tools/window.py, the line written to the window's screen.

Run from the repo root: python -I tools/test_window.py (docs/architecture/tests.md)
"""

import io
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import window  # noqa: E402


class Screen(io.StringIO):
    def close(self):
        self.kept = self.getvalue()
        super().close()


class Write(unittest.TestCase):
    def test_a_line_goes_to_the_screen(self):
        screen = Screen()
        opened = []

        def opener(name, mode, encoding):
            opened.append((name, mode, encoding))
            return screen

        window.write("boot 1/2", opener, "nt")
        self.assertEqual(opened, [("CONOUT$", "w", "utf-8")])
        self.assertEqual(screen.kept, "boot 1/2\n")

    # A shell without a window cannot open CONOUT$: the run goes on.
    def test_no_window_is_no_error(self):
        def opener(*arguments, **keywords):
            raise OSError("no console")

        window.write("boot 1/2", opener, "nt")

    # Elsewhere CONOUT$ would be an ordinary file, made in the current folder.
    def test_nothing_outside_windows(self):
        def opener(*arguments, **keywords):
            raise AssertionError("opened")

        window.write("boot 1/2", opener, "posix")


if __name__ == "__main__":
    unittest.main(testRunner=unittest.TextTestRunner(stream=sys.stdout))
