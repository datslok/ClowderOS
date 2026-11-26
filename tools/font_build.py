"""Turns a console font drawn as text into C for the kernel (docs/architecture/console.md).

Run from the repo root: python -I tools/font_build.py <font> <c file> [--preview <png> [--scale N]].
The make rule runs it for each src/**/*.font; --preview draws every glyph in a grid, to check the font by eye.

A font file: a "name <C name>" line and a "size <width> <height>" line, then each glyph as a "U+XXXX <words>" line and
exactly <height> rows of <width> characters, '#' a lit pixel and '.' an unlit one. Between glyphs, blank lines and
lines starting with '#' are comments. Code points ascend; ASCII 32-126 and U+FFFD, the replacement, are required.
"""

import argparse
import re
import struct
import sys
import zlib
from dataclasses import dataclass, field
from pathlib import Path

# Glyphs past 64 pixels are not a console's: the biggest fonts we know (Spleen) are 32x64.
MAX_SIZE = 64

REPLACEMENT = 0xFFFD
REQUIRED = list(range(0x20, 0x7F)) + [REPLACEMENT]

C_NAME = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
GLYPH_HEADER = re.compile(r"^U\+([0-9A-Fa-f]{4,6})(\s.*)?$")

# The C file's bitmap bytes per line, for a readable generated file.
BYTES_PER_LINE = 16


class FontError(Exception):
    pass


@dataclass
class Font:
    name: str
    width: int
    height: int
    # Each glyph's rows, bytes_per_row bytes each, the leftmost pixel in a byte's top bit; by code point.
    glyphs: dict = field(default_factory=dict)

    @property
    def bytes_per_row(self):
        return (self.width + 7) // 8


def is_character(code_point):
    return code_point <= 0x10FFFF and not 0xD800 <= code_point <= 0xDFFF


# A row of '#' and '.' as bytes: pixel x is bit 7 - x % 8 of byte x // 8.
def row_bytes(row, width):
    value = int(row.replace("#", "1").replace(".", "0"), 2) << ((width + 7) // 8 * 8 - width)
    return list(value.to_bytes((width + 7) // 8, "big"))


def header_value(lines, index, key):
    if index >= len(lines) or not lines[index][1].startswith(key + " "):
        raise FontError(f"line {index + 1}: the font must start with a '{key} ...' line")
    return lines[index][1][len(key) + 1:].strip()


def parse_size(text):
    parts = text.split()
    if len(parts) != 2 or not all(part.isdigit() for part in parts):
        raise FontError(f"size '{text}' is not '<width> <height>'")
    width, height = int(parts[0]), int(parts[1])
    if not (1 <= width <= MAX_SIZE and 1 <= height <= MAX_SIZE):
        raise FontError(f"size {width}x{height} is outside 1-{MAX_SIZE} pixels")
    return width, height


# The glyph whose header is at lines[index]: its code point, its rows as bytes, and the index after it.
def parse_glyph(font, lines, index, previous):
    number, header = lines[index]
    match = GLYPH_HEADER.match(header)
    if match is None:
        raise FontError(f"line {number}: '{header}' is not a glyph's 'U+XXXX' line")
    code_point = int(match.group(1), 16)
    name = f"U+{code_point:04X}"
    if not is_character(code_point):
        raise FontError(f"line {number}: {name} is not a character")
    if previous is not None and code_point <= previous:
        raise FontError(f"line {number}: {name} comes after U+{previous:04X}; code points must be ascending")
    bitmap = []
    for row in range(font.height):
        if index + 1 + row >= len(lines):
            raise FontError(f"{name} has {row} rows, not {font.height}")
        row_number, text = lines[index + 1 + row]
        where = f"line {row_number}, {name} row {row + 1}"
        if len(text) != font.width:
            raise FontError(f"{where}: '{text}' is {len(text)} pixels wide, not {font.width}")
        if text.strip("#."):
            raise FontError(f"{where}: '{text}' holds only '#' and '.'")
        bitmap += row_bytes(text, font.width)
    return code_point, bitmap, index + 1 + font.height


def parse(text):
    lines = [(number, line.rstrip()) for number, line in enumerate(text.split("\n"), start=1)]
    # Comments and blank lines are skipped between the header lines and glyphs; inside a glyph every line is a row.
    index = skip_comments(lines, 0)
    name = header_value(lines, index, "name")
    if not C_NAME.match(name):
        raise FontError(f"name '{name}' is not a C name")
    index = skip_comments(lines, index + 1)
    width, height = parse_size(header_value(lines, index, "size"))
    font = Font(name, width, height)
    index = skip_comments(lines, index + 1)
    previous = None
    while index < len(lines):
        code_point, bitmap, index = parse_glyph(font, lines, index, previous)
        font.glyphs[code_point] = bitmap
        previous = code_point
        index = skip_comments(lines, index)
    missing = [point for point in REQUIRED if point not in font.glyphs]
    if missing:
        raise FontError("missing " + ", ".join(f"U+{point:04X}" for point in missing))
    return font


# The index of the next line that is neither blank nor a comment: outside a glyph a line starting with '#' is one.
def skip_comments(lines, index):
    while index < len(lines) and (not lines[index][1] or lines[index][1].startswith("#")):
        index += 1
    return index


# Runs of consecutive code points as (first, count, index of its first glyph).
def ranges(code_points):
    runs = []
    for index, point in enumerate(code_points):
        if runs and runs[-1][0] + runs[-1][1] == point:
            first, count, glyph = runs[-1]
            runs[-1] = (first, count + 1, glyph)
        else:
            runs.append((point, 1, index))
    return runs


def to_c(font, source):
    points = sorted(font.glyphs)
    data = [byte for point in points for byte in font.glyphs[point]]
    lines = [f"// Made by tools/font_build.py from {source}; edit the font, not this file.",
             '#include "log/font.h"', "", "static const uint8_t bitmaps[] = {"]
    for start in range(0, len(data), BYTES_PER_LINE):
        lines.append("    " + " ".join(f"0x{byte:02x}," for byte in data[start:start + BYTES_PER_LINE]))
    lines += ["};", "", "static const struct FontRange ranges[] = {"]
    lines += [f"    {{.first = 0x{first:x}, .count = {count}, .glyph = {glyph}}}," for first, count, glyph in
              ranges(points)]
    lines += ["};", "", f"const struct Font {font.name} = {{",
              f"    .width = {font.width},", f"    .height = {font.height},",
              f"    .bytesPerRow = {font.bytes_per_row},", f"    .glyphCount = {len(points)},",
              f"    .rangeCount = {len(ranges(points))},", f"    .replacement = {points.index(REPLACEMENT)},",
              "    .ranges = ranges,", "    .bitmaps = bitmaps,", "};", ""]
    return "\n".join(lines)


# Every glyph in a grid, one unlit-grey pixel between glyphs and around the grid: (width, height, rows of bytes).
def preview_pixels(font, columns, scale):
    points = sorted(font.glyphs)
    grid_rows = (len(points) + columns - 1) // columns
    cell_width, cell_height = font.width * scale + 1, font.height * scale + 1
    width, height = columns * cell_width + 1, grid_rows * cell_height + 1
    rows = [bytearray(width) for _ in range(height)]
    for index, point in enumerate(points):
        left, top = 1 + index % columns * cell_width, 1 + index // columns * cell_height
        bitmap = font.glyphs[point]
        for y in range(font.height * scale):
            row = bitmap[y // scale * font.bytes_per_row:][:font.bytes_per_row]
            for x in range(font.width * scale):
                if row[x // scale // 8] & (0x80 >> (x // scale % 8)):
                    rows[top + y][left + x] = 255
    return width, height, [bytes(row) for row in rows]


def png_chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))


# A grey-scale PNG of the preview: 8 bits a pixel, each row with filter 0.
def preview_png(font, columns=16, scale=4):
    width, height, rows = preview_pixels(font, columns, scale)
    header = struct.pack(">IIBBBBB", width, height, 8, 0, 0, 0, 0)
    raw = b"".join(b"\x00" + row for row in rows)
    return (b"\x89PNG\r\n\x1a\n" + png_chunk(b"IHDR", header) + png_chunk(b"IDAT", zlib.compress(raw, 9))
            + png_chunk(b"IEND", b""))


def main(arguments):
    parser = argparse.ArgumentParser(description="Turns a console font drawn as text into C.")
    parser.add_argument("font")
    parser.add_argument("output")
    parser.add_argument("--preview")
    parser.add_argument("--scale", type=int, default=4)
    options = parser.parse_args(arguments)
    try:
        font = parse(Path(options.font).read_text(encoding="utf-8"))
    except FontError as error:
        print(f"{options.font}: {error}", file=sys.stderr)
        return 1
    output = Path(options.output)
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(to_c(font, Path(options.font).as_posix()), encoding="utf-8", newline="\n")
    if options.preview:
        Path(options.preview).write_bytes(preview_png(font, scale=options.scale))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
