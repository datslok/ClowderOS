"""Turns a console font drawn as text into C for the kernel (docs/architecture/console.md).

Run from the repo root: python -I tools/font_build.py <font> <c file> [--preview <png> [--scale N]].
The make rule runs it for each src/**/*.font; --preview draws every glyph in a grid, to check the font by eye.

A font file: a "name <C name>" line, a "size <width> <height>" line and, optionally, "lines <light> <heavy> <gap>",
which draws box drawing and block elements (U+2500-259F) by tools/font_lines.py. Then each glyph, in ascending code
points, either drawn: a "U+XXXX <words>" line and exactly <height> rows of <width> characters, '#' a lit pixel and '.'
an unlit one; or made of drawn ones: "U+XXXX <words> = U+YYYY U+ZZZZ^3", the glyphs laid over each other, each
lifted by its "^N" rows. One glyph unlifted is an alias, sharing its glyph. Between glyphs, blank lines and lines
starting with '#' are comments. ASCII 32-126 and U+FFFD, the replacement, are required.
"""

import argparse
import re
import struct
import sys
import zlib
from dataclasses import dataclass, field
from pathlib import Path

# python -I leaves the script's folder off the path; the lines drawer lives beside it.
sys.path.insert(0, str(Path(__file__).resolve().parent))
import font_lines  # noqa: E402

# Glyphs past 64 pixels are not a console's: the biggest fonts we know (Spleen) are 32x64.
MAX_SIZE = 64

REPLACEMENT = 0xFFFD
REQUIRED = list(range(0x20, 0x7F)) + [REPLACEMENT]

C_NAME = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
GLYPH_HEADER = re.compile(r"^U\+([0-9A-Fa-f]{4,6})(\s.*)?$")
# A glyph made of others: " = " then code points, each perhaps lifted.
MADE_OF = re.compile(r"\s=((?:\s+U\+[0-9A-Fa-f]{4,6}(?:\^\d+)?)+)\s*$")
PART = re.compile(r"U\+([0-9A-Fa-f]{4,6})(?:\^(\d+))?")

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
    # Characters sharing another's glyph: code point to code point.
    aliases: dict = field(default_factory=dict)

    @property
    def bytes_per_row(self):
        return (self.width + 7) // 8


def is_character(code_point):
    return code_point <= 0x10FFFF and not 0xD800 <= code_point <= 0xDFFF


def name_of(code_point):
    return f"U+{code_point:04X}"


# A row of '#' and '.' as bytes: pixel x is bit 7 - x % 8 of byte x // 8.
def row_bytes(row, width):
    value = int(row.replace("#", "1").replace(".", "0"), 2) << ((width + 7) // 8 * 8 - width)
    return list(value.to_bytes((width + 7) // 8, "big"))


def parse_size(text):
    parts = text.split()
    if len(parts) != 2 or not all(part.isdigit() for part in parts):
        raise FontError(f"size '{text}' is not '<width> <height>'")
    width, height = int(parts[0]), int(parts[1])
    if not (1 <= width <= MAX_SIZE and 1 <= height <= MAX_SIZE):
        raise FontError(f"size {width}x{height} is outside 1-{MAX_SIZE} pixels")
    return width, height


def parse_lines(text, width, height):
    parts = text.split()
    if len(parts) != 3 or not all(part.isdigit() for part in parts):
        raise FontError(f"lines '{text}' is not '<light> <heavy> <gap>'")
    light, heavy, gap = (int(part) for part in parts)
    if not (1 <= light <= heavy and gap >= 1 and 2 * light + gap <= min(width, height)):
        raise FontError(f"lines {light} {heavy} {gap} do not fit a {width}x{height} cell")
    return light, heavy, gap


# The index of the next line that is neither blank nor a comment: outside a glyph a line starting with '#' is one.
def skip_comments(lines, index):
    while index < len(lines) and (not lines[index][1] or lines[index][1].startswith("#")):
        index += 1
    return index


# The value of a "key ..." header line at lines[index], or None when that line is another.
def header_value(lines, index, key):
    if index < len(lines) and lines[index][1].startswith(key + " "):
        return lines[index][1][len(key) + 1:].strip()
    return None


def required_header(lines, index, key):
    value = header_value(lines, index, key)
    if value is None:
        raise FontError(f"line {index + 1}: the font must start with a '{key} ...' line")
    return value


def parse_rows(font, lines, index, name):
    bitmap = []
    for row in range(font.height):
        if index + row >= len(lines):
            raise FontError(f"{name} has {row} rows, not {font.height}")
        row_number, text = lines[index + row]
        where = f"line {row_number}, {name} row {row + 1}"
        if len(text) != font.width:
            raise FontError(f"{where}: '{text}' is {len(text)} pixels wide, not {font.width}")
        if text.strip("#."):
            raise FontError(f"{where}: '{text}' holds only '#' and '.'")
        bitmap += row_bytes(text, font.width)
    return bitmap


# The glyphs from lines[index] on, drawn into font.glyphs; made ones returned as (line, code point, parts), as their
# parts may come later in the file.
def parse_glyphs(font, lines, index):
    made = []
    previous = None
    while index < len(lines):
        number, header = lines[index]
        match = GLYPH_HEADER.match(header)
        if match is None:
            raise FontError(f"line {number}: '{header}' is not a glyph's 'U+XXXX' line")
        code_point = int(match.group(1), 16)
        name = name_of(code_point)
        if not is_character(code_point):
            raise FontError(f"line {number}: {name} is not a character")
        if previous is not None and code_point <= previous:
            raise FontError(f"line {number}: {name} comes after {name_of(previous)}; code points must be ascending")
        previous = code_point
        parts = MADE_OF.search(header)
        if parts is not None:
            made.append((number, code_point, [(int(point, 16), int(lift or 0)) for point, lift in
                                              PART.findall(parts.group(1))]))
            index += 1
        else:
            font.glyphs[code_point] = parse_rows(font, lines, index + 1, name)
            index += 1 + font.height
        index = skip_comments(lines, index)
    return made


# A glyph moved up by lift rows; a lit pixel lifted out of the cell is refused.
def lifted(font, bitmap, lift, where):
    cut = lift * font.bytes_per_row
    if any(bitmap[:cut]):
        raise FontError(f"{where}: lifting by {lift} rows moves lit pixels out of the cell")
    return bitmap[cut:] + [0] * cut


def build_made(font, made):
    drawn = dict(font.glyphs)
    for number, code_point, parts in made:
        where = f"line {number}, {name_of(code_point)}"
        for part, _ in parts:
            if part not in drawn:
                raise FontError(f"{where}: {name_of(part)} is not a drawn glyph")
        if len(parts) == 1 and parts[0][1] == 0:
            font.aliases[code_point] = parts[0][0]
            continue
        bitmap = [0] * (font.height * font.bytes_per_row)
        for part, lift in parts:
            bitmap = [a | b for a, b in zip(bitmap, lifted(font, drawn[part], lift, where))]
        font.glyphs[code_point] = bitmap


def add_lines(font, light, heavy, gap):
    for code_point, rows in font_lines.draw_all(font.width, font.height, light, heavy, gap).items():
        if code_point in font.glyphs:
            raise FontError(f"{name_of(code_point)} is drawn by the 'lines' header; the font must not draw it too")
        font.glyphs[code_point] = [byte for row in rows for byte in row_bytes(row, font.width)]


def parse(text):
    lines = [(number, line.rstrip()) for number, line in enumerate(text.split("\n"), start=1)]
    index = skip_comments(lines, 0)
    name = required_header(lines, index, "name")
    if not C_NAME.match(name):
        raise FontError(f"name '{name}' is not a C name")
    index = skip_comments(lines, index + 1)
    width, height = parse_size(required_header(lines, index, "size"))
    font = Font(name, width, height)
    index = skip_comments(lines, index + 1)
    line_widths = header_value(lines, index, "lines")
    if line_widths is not None:
        line_widths = parse_lines(line_widths, width, height)
        index = skip_comments(lines, index + 1)
    made = parse_glyphs(font, lines, index)
    if line_widths is not None:
        add_lines(font, *line_widths)
    build_made(font, made)
    missing = [point for point in REQUIRED if point not in font.glyphs and point not in font.aliases]
    if missing:
        raise FontError("missing " + ", ".join(name_of(point) for point in missing))
    return font


# Runs of consecutive code points with consecutive glyphs, as (first, count, index of its first glyph), from
# (code point, glyph index) pairs in code point order.
def ranges(pairs):
    runs = []
    for point, glyph in pairs:
        if runs and runs[-1][0] + runs[-1][1] == point and runs[-1][2] + runs[-1][1] == glyph:
            first, count, start = runs[-1]
            runs[-1] = (first, count + 1, start)
        else:
            runs.append((point, 1, glyph))
    return runs


# Every character's glyph index: drawn and made glyphs in code point order, aliases sharing their target's.
def glyph_indices(font):
    order = {point: index for index, point in enumerate(sorted(font.glyphs))}
    every = {point: order[point] for point in font.glyphs} | {point: order[target] for point, target in
                                                              font.aliases.items()}
    return sorted(every.items())


def to_c(font, source):
    points = sorted(font.glyphs)
    data = [byte for point in points for byte in font.glyphs[point]]
    pairs = glyph_indices(font)
    runs = ranges(pairs)
    lines = [f"// Made by tools/font_build.py from {source}; edit the font, not this file.",
             '#include "log/font.h"', "", "static const uint8_t bitmaps[] = {"]
    for start in range(0, len(data), BYTES_PER_LINE):
        lines.append("    " + " ".join(f"0x{byte:02x}," for byte in data[start:start + BYTES_PER_LINE]))
    lines += ["};", "", "static const struct FontRange ranges[] = {"]
    lines += [f"    {{.first = 0x{first:x}, .count = {count}, .glyph = {glyph}}}," for first, count, glyph in runs]
    lines += ["};", "", f"const struct Font {font.name} = {{",
              f"    .width = {font.width},", f"    .height = {font.height},",
              f"    .bytesPerRow = {font.bytes_per_row},", f"    .glyphCount = {len(points)},",
              f"    .rangeCount = {len(runs)},", f"    .replacement = {dict(pairs)[REPLACEMENT]},",
              "    .ranges = ranges,", "    .bitmaps = bitmaps,", "};", ""]
    return "\n".join(lines)


# Every glyph in a grid, one unlit pixel between glyphs and around the grid: (width, height, rows of bytes).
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
