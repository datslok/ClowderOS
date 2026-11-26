"""Reads the console's text back from a screenshot, so a boot test checks what the screen shows
(docs/architecture/qemu-runner.md).

The screenshot is QEMU's PPM, read in each of the kernel's fonts, the one reading the most characters kept. The grid
is found as the console lays it out: as many cells as fit, centred. Each cell is matched against the font's glyphs: its pixels either the background (the top-left pixel of the first cell, empty in
every glyph of ours) or one colour, in a glyph's shape. An expectation is a text some row holds, or "#rrggbb text" for
a text whose every cell is that colour.
"""

import re
from pathlib import Path

# A cell matching no glyph, or drawn in more than one colour.
UNKNOWN = "\0"

COLOUR = re.compile(r"^#([0-9a-fA-F]{6}) (.*)$", re.DOTALL)


class ScreenError(Exception):
    pass


# A binary PPM (P6) with 8 bits a channel: (width, height, pixels as RGB bytes). Comments may sit in the header.
def read_ppm(data):
    fields = []
    at = 0
    while len(fields) < 4:
        while at < len(data) and data[at:at + 1].isspace():
            at += 1
        if data[at:at + 1] == b"#":
            at = data.index(b"\n", at)
            continue
        start = at
        while at < len(data) and not data[at:at + 1].isspace():
            at += 1
        fields.append(data[start:at])
    at += 1
    if fields[0] != b"P6" or fields[3] != b"255":
        raise ScreenError(f"not an 8-bit binary PPM: {fields[0]!r}, {fields[3]!r}")
    width, height = int(fields[1]), int(fields[2])
    pixels = data[at:]
    if len(pixels) != width * height * 3:
        raise ScreenError(f"{len(pixels)} bytes of pixels, not {width * height * 3}")
    return width, height, pixels


# The glyphs by their bitmap, so a cell's shape finds its character.
def glyphs_by_shape(font):
    return {tuple(bitmap): chr(point) for point, bitmap in sorted(font.glyphs.items(), reverse=True)}


def read_cell(pixels, width, left, top, font, background, shapes):
    bitmap = [0] * (font.height * font.bytes_per_row)
    colour = None
    for y in range(font.height):
        row = (top + y) * width
        for x in range(font.width):
            at = (row + left + x) * 3
            pixel = tuple(pixels[at:at + 3])
            if pixel == background:
                continue
            if colour is not None and pixel != colour:
                return UNKNOWN, None
            colour = pixel
            bitmap[y * font.bytes_per_row + x // 8] |= 0x80 >> (x % 8)
    return shapes.get(tuple(bitmap), UNKNOWN), colour


# The screen as rows of (character, colour), colour None for a blank cell.
def read_screen(width, height, pixels, font):
    columns, rows = width // font.width, height // font.height
    left, top = (width - columns * font.width) // 2, (height - rows * font.height) // 2
    background = tuple(pixels[(top * width + left) * 3:(top * width + left) * 3 + 3])
    shapes = glyphs_by_shape(font)
    return [[read_cell(pixels, width, left + column * font.width, top + row * font.height, font, background, shapes)
             for column in range(columns)] for row in range(rows)]


def parse_expectation(expectation):
    if not expectation.startswith("#"):
        return expectation, None
    match = COLOUR.match(expectation)
    if match is None:
        raise ScreenError(f"not '#rrggbb text': {expectation!r}")
    return match.group(2), tuple(bytes.fromhex(match.group(1)))


def shows(rows, expectation):
    text, colour = parse_expectation(expectation)
    for row in rows:
        line = "".join(character for character, _ in row)
        start = line.find(text)
        while start >= 0:
            if colour is None or all(cell[1] == colour for cell in row[start:start + len(text)] if cell[0] != " "):
                return True
            start = line.find(text, start + 1)
    return False


def characters_read(rows):
    return sum(character not in (UNKNOWN, " ") for row in rows for character, _ in row)


# The screen read in whichever font reads the most characters: the kernel picks its font by the screen's size, and
# this need not know its rule.
def read_screen_in_any(width, height, pixels, fonts):
    return max((read_screen(width, height, pixels, font) for font in fonts), key=characters_read)


# The expectations a screenshot does not meet; all of them when it cannot be read.
def missing_texts(picture, fonts, expectations):
    try:
        rows = read_screen_in_any(*read_ppm(Path(picture).read_bytes()), fonts)
    except (OSError, ScreenError, ValueError):
        return list(expectations)
    return [expectation for expectation in expectations if not shows(rows, expectation)]
