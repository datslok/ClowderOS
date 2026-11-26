"""Tests of tools/font_lines.py, which draws box drawing and block elements from a font's line widths.

Run from the repo root: python -I tools/test_font_lines.py (docs/architecture/console.md)
"""

import sys
import unittest
from pathlib import Path

TOOLS_FOLDER = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS_FOLDER))

import font_lines  # noqa: E402

# 8x16 with light lines 1 pixel, heavy 2, double lines 1 pixel apart by 2: font8x16's.
GLYPHS = font_lines.draw_all(8, 16, 1, 2, 2)


def lit(rows):
    return sum(row.count("#") for row in rows)


class Lines(unittest.TestCase):
    # Every character from U+2500 to U+259F, each drawn and no two alike.
    def test_all_160_are_drawn_and_differ(self):
        self.assertEqual(sorted(GLYPHS), list(range(0x2500, 0x25A0)))
        self.assertTrue(all(lit(rows) > 0 for rows in GLYPHS.values()))
        self.assertEqual(len({tuple(rows) for rows in GLYPHS.values()}), 160)

    # Centred: the light line on row 7 and column 3, the heavy on rows 7-8 and columns 3-4, so neighbours meet.
    def test_lines_are_centred_and_reach_the_edges(self):
        self.assertEqual(GLYPHS[0x2500][7], "########")
        self.assertEqual(lit(GLYPHS[0x2500]), 8)
        self.assertEqual({row for row in GLYPHS[0x2502]}, {"...#...."})
        self.assertEqual(GLYPHS[0x2501][7:9], ["########"] * 2)
        self.assertEqual(GLYPHS[0x2503][0], "...##...")
        self.assertEqual(GLYPHS[0x253C][7], "########")
        self.assertEqual(GLYPHS[0x253C][0], "...#....")

    # Double lines' corners stay open on the inside: the inner line turns at the inner corner.
    def test_a_double_corner(self):
        self.assertEqual(GLYPHS[0x2554], ["........"] * 6 + ["..######", "..#.....", "..#.....", "..#..###"] +
                         ["..#..#.."] * 6)

    def test_a_double_cross_has_four_corners(self):
        self.assertEqual(GLYPHS[0x256C], ["..#..#.."] * 6 + ["###..###", "........", "........", "###..###"] +
                         ["..#..#.."] * 6)

    # Single meeting double: a single line through the doubles crosses them; one stopping meets the near line;
    # a single corner joins the far line.
    def test_single_and_double_lines_join(self):
        self.assertEqual(GLYPHS[0x256B][7], "########")
        self.assertEqual(GLYPHS[0x255F][7], "..#..###")
        self.assertEqual(GLYPHS[0x2552][6:10], ["...#####", "...#....", "...#....", "...#####"])
        self.assertEqual(GLYPHS[0x2553][7], "..######")

    # A rounded corner meets the straight lines at the edges where they lie.
    def test_arcs_meet_the_lines_at_the_edges(self):
        self.assertEqual(GLYPHS[0x256D][7][7], "#")
        self.assertEqual(GLYPHS[0x256D][15], "...#....")
        self.assertEqual(GLYPHS[0x256F][0], "...#....")
        self.assertEqual(GLYPHS[0x256F][7][0], "#")

    def test_dashes(self):
        self.assertEqual(GLYPHS[0x2504][7], "##.#.##.")
        self.assertEqual(GLYPHS[0x2508][7], "#.#.#.#.")
        self.assertEqual([row[3] for row in GLYPHS[0x254E]], list("..####....####.."))


class Blocks(unittest.TestCase):
    def test_eighths_halves_and_quadrants(self):
        self.assertEqual(GLYPHS[0x2584], ["........"] * 8 + ["########"] * 8)
        self.assertEqual(GLYPHS[0x2581], ["........"] * 14 + ["########"] * 2)
        self.assertEqual(set(GLYPHS[0x2590]), {"....####"})
        self.assertEqual(set(GLYPHS[0x258F]), {"#......."})
        self.assertEqual(lit(GLYPHS[0x2588]), 128)
        self.assertEqual(GLYPHS[0x259A], ["####...."] * 8 + ["....####"] * 8)

    # A quarter, half and three quarters of the pixels.
    def test_shades(self):
        self.assertEqual([lit(GLYPHS[point]) for point in (0x2591, 0x2592, 0x2593)], [32, 64, 96])


# Twice the size, the lines twice as wide, as font16x32 asks: still centred.
class Larger(unittest.TestCase):
    def test_lines_scale_with_their_widths(self):
        glyphs = font_lines.draw_all(16, 32, 2, 4, 4)
        self.assertEqual(glyphs[0x2500][15:17], ["#" * 16] * 2)
        self.assertEqual(glyphs[0x2502][0], ".......##.......")
        self.assertEqual(glyphs[0x2551][0], "....##....##....")


if __name__ == "__main__":
    unittest.main(testRunner=unittest.TextTestRunner(stream=sys.stdout))
