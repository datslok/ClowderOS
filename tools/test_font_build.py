"""Tests of tools/font_build.py, which turns a font drawn as text into C.

Run from the repo root: python -I tools/test_font_build.py (docs/architecture/console.md)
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

import font_build  # noqa: E402

REPO_ROOT = TOOLS_FOLDER.parent


# A glyph's text: its header line, then its rows.
def glyph(code_point, rows, name=""):
    return f"U+{code_point:04X} {name}\n" + "".join(row + "\n" for row in rows)


BLANK_4X2 = ["....", "...."]


# A 4x2 font holding ASCII and U+FFFD, each glyph blank unless given in drawn: {code point: rows}.
def small_font(drawn=None, header="name testFont\nsize 4 2\n", skip=()):
    drawn = drawn or {}
    points = [point for point in list(range(0x20, 0x7F)) + [0xFFFD] if point not in skip]
    return header + "".join(glyph(point, drawn.get(point, BLANK_4X2)) for point in points)


class Parse(unittest.TestCase):
    def test_a_glyph_becomes_its_rows_of_bits_leftmost_pixel_in_the_top_bit(self):
        font = font_build.parse(small_font({0x41: ["#..#", ".##."]}))
        self.assertEqual(font.name, "testFont")
        self.assertEqual((font.width, font.height), (4, 2))
        self.assertEqual(font.glyphs[0x41], [0b10010000, 0b01100000])

    # A row wider than 8 pixels takes 2 bytes, padded with zero bits on the right, as PSF's rows.
    def test_wide_rows_take_whole_bytes(self):
        rows = ["#.........#", "..........."]
        text = "name wide\nsize 11 2\n" + "".join(
            glyph(point, rows if point == 0x41 else ["." * 11] * 2) for point in list(range(0x20, 0x7F)) + [0xFFFD])
        font = font_build.parse(text)
        self.assertEqual(font.glyphs[0x41], [0b10000000, 0b00100000, 0, 0])

    def test_comments_and_blank_lines_between_glyphs_are_skipped(self):
        text = small_font().replace("U+0041", "# the capitals\n\nU+0041")
        self.assertIn(0x41, font_build.parse(text).glyphs)


class Refuse(unittest.TestCase):
    def refused(self, text, words):
        with self.assertRaises(font_build.FontError) as caught:
            font_build.parse(text)
        self.assertIn(words, str(caught.exception))

    def test_a_row_of_the_wrong_width(self):
        self.refused(small_font({0x41: ["#..", "...."]}), "U+0041 row 1")

    def test_a_row_with_other_characters(self):
        self.refused(small_font({0x41: ["#.x.", "...."]}), "only '#' and '.'")

    # A glyph cut short reads the next glyph's header as a row, which is refused rather than shifting every glyph.
    def test_a_glyph_cut_short(self):
        self.refused(small_font({0x41: ["####"]}), "U+0041")

    def test_code_points_out_of_order(self):
        text = small_font(skip=[0x41]).replace("U+0042", glyph(0x42, BLANK_4X2) + "U+0041", 1)
        self.refused(text, "ascending")

    def test_a_code_point_twice(self):
        self.refused(small_font().replace("U+0042", glyph(0x41, BLANK_4X2) + "U+0042", 1), "ascending")

    def test_surrogates_and_code_points_past_unicode(self):
        self.refused(small_font() + glyph(0xD800, BLANK_4X2), "not a character")
        self.refused(small_font() + glyph(0x110000, BLANK_4X2), "not a character")

    def test_a_missing_ascii_character(self):
        self.refused(small_font(skip=[0x7E]), "U+007E")

    def test_a_missing_replacement_character(self):
        self.refused(small_font(skip=[0xFFFD]), "U+FFFD")

    def test_a_missing_or_bad_header(self):
        self.refused(small_font(header="size 4 2\n"), "name")
        self.refused(small_font(header="name testFont\n"), "size")
        self.refused(small_font(header="name test-font\nsize 4 2\n"), "C name")
        self.refused(small_font(header="name testFont\nsize 0 2\n"), "size")
        self.refused(small_font(header="name testFont\nsize 4 65\n"), "size")


class Ranges(unittest.TestCase):
    # Runs of consecutive code points, each with the index of its first glyph, as FreeBSD's vt fonts.
    def test_consecutive_code_points_share_a_range(self):
        self.assertEqual(font_build.ranges([0x20, 0x21, 0x22, 0x41, 0xFFFD]),
                         [(0x20, 3, 0), (0x41, 1, 3), (0xFFFD, 1, 4)])


class Generate(unittest.TestCase):
    def test_the_c_holds_the_bitmaps_the_ranges_and_the_replacement(self):
        c = font_build.to_c(font_build.parse(small_font({0x20: ["#...", "...#"]})), "fonts/test.font")
        self.assertIn('#include "log/font.h"', c)
        self.assertIn("fonts/test.font", c)
        self.assertIn("const struct Font testFont = {", c)
        self.assertIn("0x80, 0x10,", c)
        self.assertIn("{.first = 0x20, .count = 95, .glyph = 0}", c)
        self.assertIn("{.first = 0xfffd, .count = 1, .glyph = 95}", c)
        self.assertIn(".replacement = 95", c)
        self.assertIn(".glyphCount = 96", c)

    def test_the_kernels_fonts_build(self):
        for path in sorted((REPO_ROOT / "src").rglob("*.font")):
            font = font_build.parse(path.read_text(encoding="utf-8"))
            self.assertIn(0xFFFD, font.glyphs, path)


# The preview: every glyph in a grid, white on black, as a PNG for checking by eye.
class Preview(unittest.TestCase):
    def test_the_glyphs_sit_in_a_grid_one_pixel_apart(self):
        font = font_build.parse(small_font({0x20: ["#...", "...."], 0x21: ["...#", "...."]}))
        width, height, rows = font_build.preview_pixels(font, columns=16, scale=1)
        # 16 columns of 4 pixels, 6 rows of 2 for 96 glyphs, one pixel between them and around the grid.
        self.assertEqual((width, height), (16 * 5 + 1, 6 * 3 + 1))
        self.assertEqual(rows[1][1:6], bytes([255, 0, 0, 0, 0]))
        self.assertEqual(rows[1][6:10], bytes([0, 0, 0, 255]))

    def test_scale_grows_each_pixel(self):
        font = font_build.parse(small_font({0x20: ["#...", "...."]}))
        width, height, rows = font_build.preview_pixels(font, columns=16, scale=2)
        self.assertEqual((width, height), (16 * 9 + 1, 6 * 5 + 1))
        self.assertEqual([rows[y][x] for y in (1, 2) for x in (1, 2, 3)], [255, 255, 0, 255, 255, 0])

    def test_the_png_holds_the_pixels(self):
        font = font_build.parse(small_font({0x20: ["#...", "...."]}))
        picture = font_build.preview_png(font, columns=16, scale=1)
        self.assertEqual(picture[:8], b"\x89PNG\r\n\x1a\n")
        self.assertEqual(struct.unpack(">II", picture[16:24]), (81, 19))
        tag = picture.index(b"IDAT")
        length = struct.unpack(">I", picture[tag - 4:tag])[0]
        raw = zlib.decompress(picture[tag + 4:tag + 4 + length])
        # Each row is a filter byte (0, none) and its pixels; row 1's first pixel is the border, its second lit.
        self.assertEqual(raw[82:84], bytes([0, 0]))
        self.assertEqual(raw[84], 255)


class Command(unittest.TestCase):
    def test_it_writes_the_c_file(self):
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "test.font"
            source.write_text(small_font(), encoding="utf-8")
            output = Path(folder) / "out" / "test.c"
            self.assertEqual(font_build.main([str(source), str(output)]), 0)
            self.assertIn("const struct Font testFont", output.read_text(encoding="utf-8"))

    def test_a_bad_font_fails_with_its_line(self):
        with tempfile.TemporaryDirectory() as folder:
            source = Path(folder) / "test.font"
            source.write_text(small_font({0x41: ["#..", "...."]}), encoding="utf-8")
            output = Path(folder) / "test.c"
            errors = io.StringIO()
            with contextlib.redirect_stderr(errors):
                self.assertEqual(font_build.main([str(source), str(output)]), 1)
            self.assertIn("U+0041 row 1", errors.getvalue())
            self.assertFalse(output.exists())


if __name__ == "__main__":
    unittest.main()
