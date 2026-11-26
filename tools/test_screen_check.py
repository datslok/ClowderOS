"""Tests of tools/screen_check.py, which reads the console's text back from a screenshot.

Run from the repo root: python -I tools/test_screen_check.py (docs/architecture/qemu-runner.md)
"""

import sys
import tempfile
import unittest
from pathlib import Path

TOOLS_FOLDER = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS_FOLDER))

import font_build  # noqa: E402
import screen_check  # noqa: E402

FONTS_FOLDER = TOOLS_FOLDER.parent / "src/log/fonts"
FONT = font_build.parse((FONTS_FOLDER / "font8x16.font").read_text(encoding="utf-8"))
LARGE = font_build.parse((FONTS_FOLDER / "font16x32.font").read_text(encoding="utf-8"))
BACKGROUND = (0x16, 0x16, 0x1D)
GREY = (0xC8, 0xC8, 0xC8)
YELLOW = (0xE0, 0xB8, 0x46)


# A screen as the console draws it: the grid centred, each line's characters in its colour on the background.
def drawn(width, height, lines, font=FONT):
    pixels = bytearray(bytes(BACKGROUND) * width * height)
    columns, rows = width // font.width, height // font.height
    left, top = (width - columns * font.width) // 2, (height - rows * font.height) // 2
    for row, (text, colour) in enumerate(lines):
        for column, character in enumerate(text):
            bitmap = font.glyphs.get(ord(character), font.glyphs[0xFFFD])
            for y in range(font.height):
                for x in range(font.width):
                    if bitmap[y * font.bytes_per_row + x // 8] & (0x80 >> (x % 8)):
                        at = ((top + row * font.height + y) * width + left + column * font.width + x) * 3
                        pixels[at:at + 3] = bytes(colour)
    return bytes(pixels)


def ppm(width, height, pixels, header=None):
    return (header or f"P6\n{width} {height}\n255\n").encode() + pixels


class ReadPpm(unittest.TestCase):
    def test_the_size_and_pixels_are_read(self):
        width, height, pixels = screen_check.read_ppm(ppm(2, 1, b"\x01\x02\x03\x04\x05\x06"))
        self.assertEqual((width, height, pixels), (2, 1, b"\x01\x02\x03\x04\x05\x06"))

    # A comment may sit in the header, as the format allows.
    def test_comments_in_the_header_are_skipped(self):
        data = ppm(1, 1, b"\x09\x08\x07", header="P6\n# made by QEMU\n1 1\n255\n")
        self.assertEqual(screen_check.read_ppm(data), (1, 1, b"\x09\x08\x07"))

    def test_other_formats_are_refused(self):
        for header in ["P3\n1 1\n255\n", "P6\n1 1\n65535\n"]:
            with self.assertRaises(screen_check.ScreenError):
                screen_check.read_ppm(ppm(1, 1, b"\x00\x00\x00", header=header))
        with self.assertRaises(screen_check.ScreenError):
            screen_check.read_ppm(ppm(2, 2, b"\x00\x00\x00"))


class ReadScreen(unittest.TestCase):
    # Each cell becomes its character and colour; a centred grid (70 pixels: 8 columns, 3 pixels in) is found too.
    def test_the_text_and_its_colours_are_read_back(self):
        pixels = drawn(70, 40, [("Hi there", GREY), ("w!", YELLOW)])
        rows = screen_check.read_screen(70, 40, pixels, FONT)
        self.assertEqual(len(rows), 2)
        self.assertEqual("".join(character for character, _ in rows[0]), "Hi there")
        self.assertEqual("".join(character for character, _ in rows[1]), "w!      ")
        self.assertEqual(rows[0][0][1], GREY)
        self.assertEqual(rows[1][1][1], YELLOW)
        self.assertIsNone(rows[1][3][1])

    # A cell matching no glyph, or drawn in two colours, is not taken for a character.
    def test_an_unknown_cell_reads_as_nothing(self):
        pixels = bytearray(drawn(16, 16, [("AB", GREY)]))
        pixels[(5 * 16 + 1) * 3:(5 * 16 + 1) * 3 + 3] = bytes(YELLOW)
        pixels[(5 * 16 + 9) * 3:(5 * 16 + 9) * 3 + 3] = bytes(YELLOW)
        rows = screen_check.read_screen(16, 16, bytes(pixels), FONT)
        self.assertEqual(rows[0][0][0], screen_check.UNKNOWN)
        self.assertEqual(rows[0][1][0], screen_check.UNKNOWN)


class Expectations(unittest.TestCase):
    def setUp(self):
        self.rows = screen_check.read_screen(160, 32, drawn(160, 32, [("[ 0] boot: up", GREY),
                                                                         ("[ 0] warn: hot", YELLOW)]), FONT)

    def test_a_text_anywhere_on_a_row_is_found(self):
        self.assertTrue(screen_check.shows(self.rows, "boot: up"))
        self.assertFalse(screen_check.shows(self.rows, "boot: down"))

    # "#rrggbb text": the text's every cell in that colour.
    def test_a_colour_must_match_every_cell(self):
        self.assertTrue(screen_check.shows(self.rows, "#e0b846 warn: hot"))
        self.assertFalse(screen_check.shows(self.rows, "#c8c8c8 warn: hot"))
        self.assertFalse(screen_check.shows(self.rows, "#e0b846 boot: up"))

    def test_a_bad_colour_is_refused(self):
        with self.assertRaises(screen_check.ScreenError):
            screen_check.shows(self.rows, "#e0b8 warn")

    def test_the_missing_texts_are_listed(self):
        with tempfile.TemporaryDirectory() as folder:
            picture = Path(folder) / "screen.ppm"
            picture.write_bytes(ppm(160, 32, drawn(160, 32, [("[ 0] boot: up", GREY)])))
            self.assertEqual(screen_check.missing_texts(picture, [FONT], ["boot: up", "#e0b846 boot: up", "gone"]),
                             ["#e0b846 boot: up", "gone"])
            self.assertEqual(screen_check.missing_texts(Path(folder) / "none.ppm", [FONT], ["x"]), ["x"])

    # The kernel picks its font by the screen's size; the check reads the picture in whichever font reads most.
    def test_the_font_that_reads_most_is_kept(self):
        pixels = drawn(320, 64, [("[ 0] big: text", GREY)], font=LARGE)
        rows = screen_check.read_screen_in_any(320, 64, pixels, [FONT, LARGE])
        self.assertTrue(screen_check.shows(rows, "#c8c8c8 big: text"))
        rows = screen_check.read_screen_in_any(160, 64, drawn(160, 64, [("small", GREY)]), [LARGE, FONT])
        self.assertTrue(screen_check.shows(rows, "small"))


if __name__ == "__main__":
    unittest.main(testRunner=unittest.TextTestRunner(stream=sys.stdout))
