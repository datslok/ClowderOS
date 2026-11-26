"""Tests of tools/picture_build.py, which turns a picture drawn as text into C.

Run from the repo root: python -I tools/test_picture_build.py (docs/architecture/console.md)
"""

import contextlib
import io
import struct
import sys
import tempfile
import unittest
import zlib
from pathlib import Path

TOOLS_FOLDER = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS_FOLDER))

import picture_build  # noqa: E402

REPO_ROOT = TOOLS_FOLDER.parent

SMALL = """# a comment
name testPicture
size 3 2

colour k 121216
# between the colours
colour o e0801f

k.o
oo.
"""


def parse_error(text):
    with unittest.TestCase().assertRaises(picture_build.PictureError) as caught:
        picture_build.parse(text)
    return str(caught.exception)


class Parse(unittest.TestCase):
    # Each pixel its colour's number, from 1 in the order the colours are named; '.' is 0, clear.
    def test_pixels_become_colour_numbers(self):
        picture = picture_build.parse(SMALL)
        self.assertEqual(picture.name, "testPicture")
        self.assertEqual((picture.width, picture.height), (3, 2))
        self.assertEqual(picture.colours, [(0x12, 0x12, 0x16), (0xE0, 0x80, 0x1F)])
        self.assertEqual(picture.pixels, [1, 0, 2, 2, 2, 0])

    def test_the_headers_are_required_and_checked(self):
        self.assertIn("'name", parse_error(SMALL.replace("name testPicture\n", "")))
        self.assertIn("C name", parse_error(SMALL.replace("testPicture", "test-picture")))
        self.assertIn("'size", parse_error(SMALL.replace("size 3 2\n", "")))
        self.assertIn("outside", parse_error(SMALL.replace("size 3 2", "size 0 2")))
        self.assertIn("outside", parse_error(SMALL.replace("size 3 2", "size 3 1025")))

    def test_colours_are_one_letter_and_six_hex_digits(self):
        self.assertIn("colour", parse_error(SMALL.replace("colour k 121216", "colour k 12121")))
        self.assertIn("colour", parse_error(SMALL.replace("colour k 121216", "colour kk 121216")))
        self.assertIn("twice", parse_error(SMALL.replace("colour o e0801f", "colour k e0801f")))
        self.assertIn("'.'", parse_error(SMALL.replace("colour k 121216", "colour . 121216")))
        self.assertIn("'#'", parse_error(SMALL.replace("colour k 121216", "colour # 121216")))

    # The kernel's struct holds at most 15: a pixel is a byte, but the screen converts every colour first.
    def test_at_most_15_colours(self):
        letters = "abcdefghijklmnop"
        colours = "".join(f"colour {letter} 000000\n" for letter in letters)
        text = f"name many\nsize 1 1\n{colours}a\n"
        self.assertIn("15", parse_error(text))
        self.assertEqual(len(picture_build.parse(text.replace("colour p 000000\n", "")).colours), 15)

    def test_rows_must_match_the_size_and_name_colours(self):
        self.assertIn("2 rows", parse_error(SMALL + "ooo\n"))
        self.assertIn("1 rows", parse_error(SMALL.replace("oo.\n", "")))
        self.assertIn("row 2", parse_error(SMALL.replace("oo.", "oo")))
        self.assertIn("'x'", parse_error(SMALL.replace("oo.", "ox.")))

    def test_the_kernels_pictures_build(self):
        paths = sorted((REPO_ROOT / "src").rglob("*.picture"))
        self.assertTrue(paths)
        for path in paths:
            picture_build.parse(path.read_text(encoding="utf-8"))


class Generate(unittest.TestCase):
    def test_the_c_holds_the_colours_and_the_pixels(self):
        c = picture_build.to_c(picture_build.parse(SMALL), "pictures/test.picture")
        self.assertIn('#include "log/picture.h"', c)
        self.assertIn("pictures/test.picture", c)
        self.assertIn("{.red = 0x12, .green = 0x12, .blue = 0x16},", c)
        self.assertIn("{.red = 0xe0, .green = 0x80, .blue = 0x1f},", c)
        self.assertIn("1, 0, 2, 2, 2, 0,", c)
        self.assertIn("const struct Picture testPicture = {", c)
        self.assertIn(".width = 3,", c)
        self.assertIn(".height = 2,", c)
        self.assertIn(".colourCount = 2,", c)


class Preview(unittest.TestCase):
    # Clear pixels in the panic screen's background, each pixel scale x scale.
    def test_the_png_holds_the_picture_scaled(self):
        png = picture_build.preview_png(picture_build.parse(SMALL), scale=2, background=(1, 2, 3))
        self.assertEqual(png[:8], b"\x89PNG\r\n\x1a\n")
        self.assertEqual(struct.unpack(">II", png[16:24]), (6, 4))
        tag = png.index(b"IDAT")
        length = struct.unpack(">I", png[tag - 4:tag])[0]
        raw = zlib.decompress(png[tag + 4:tag + 4 + length])
        # Each row is a filter byte (0, none) and 6 RGB pixels.
        row = 1 + 6 * 3
        self.assertEqual(raw[0], 0)
        self.assertEqual(raw[1:7], bytes([0x12, 0x12, 0x16] * 2))
        self.assertEqual(raw[7:13], bytes([1, 2, 3] * 2))
        self.assertEqual(raw[row + 1:row + 4], bytes([0x12, 0x12, 0x16]))
        self.assertEqual(raw[2 * row + 1:2 * row + 4], bytes([0xE0, 0x80, 0x1F]))


class Command(unittest.TestCase):
    def test_it_writes_the_c_file_and_the_preview(self):
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "test.picture"
            source.write_text(SMALL, encoding="utf-8")
            output = Path(folder) / "out" / "test.c"
            preview = Path(folder) / "test.png"
            self.assertEqual(picture_build.main([str(source), str(output), "--preview", str(preview)]), 0)
            self.assertIn("const struct Picture testPicture", output.read_text(encoding="utf-8"))
            self.assertEqual(preview.read_bytes()[:8], b"\x89PNG\r\n\x1a\n")

    def test_a_bad_picture_fails_with_its_line(self):
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "test.picture"
            source.write_text(SMALL.replace("oo.", "ox."), encoding="utf-8")
            output = Path(folder) / "test.c"
            errors = io.StringIO()
            with contextlib.redirect_stderr(errors):
                self.assertEqual(picture_build.main([str(source), str(output)]), 1)
            self.assertIn("line 10", errors.getvalue())
            self.assertFalse(output.exists())


if __name__ == "__main__":
    unittest.main()
