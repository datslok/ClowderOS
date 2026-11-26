"""Turns a picture drawn as text into C for the kernel: the panic screen's cat (docs/architecture/console.md).

Run from the repo root: python -I tools/picture_build.py <picture> <c file> [--preview <png> [--scale N]].
The make rule runs it for each src/**/*.picture; --preview draws it on the panic screen's background, to check by eye.

A picture file: a "name <C name>" line, a "size <width> <height>" line, then up to 15 "colour <letter> <rrggbb>"
lines, then exactly <height> rows of <width> characters, each a colour's letter or '.' for a clear pixel. Before the
rows, blank lines and lines starting with '#' are comments.
"""

import argparse
import re
import sys
from dataclasses import dataclass, field
from pathlib import Path

# python -I leaves the script's folder off the path; the PNG writer lives beside it.
sys.path.insert(0, str(Path(__file__).resolve().parent))
import png  # noqa: E402

# Bigger than any screen's picture needs: the kernel scales it up.
MAX_SIZE = 1024
# The kernel's struct Picture holds at most this many (src/log/picture.h).
MAX_COLOURS = 15
CLEAR = "."
COMMENT = "#"
# The background of the panic screen, the console's black (src/log/console.c), for the preview.
BACKGROUND = (0x16, 0x16, 0x1D)

C_NAME = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
COLOUR = re.compile(r"^colour (\S) ([0-9A-Fa-f]{6})$")

# The C file's pixels per line: one row of the cat each.
PIXELS_PER_LINE = 64


class PictureError(Exception):
    pass


@dataclass
class Picture:
    name: str
    width: int
    height: int
    # (red, green, blue) each; colour i is pixel value i + 1.
    colours: list = field(default_factory=list)
    # Row by row, 0 clear, else a colour's number.
    pixels: list = field(default_factory=list)


def skip_comments(lines, index):
    while index < len(lines) and (not lines[index][1] or lines[index][1].startswith(COMMENT)):
        index += 1
    return index


def required_header(lines, index, key):
    if index < len(lines) and lines[index][1].startswith(key + " "):
        return lines[index][1][len(key) + 1:].strip()
    raise PictureError(f"the picture must start with a '{key} ...' line")


def parse_size(text):
    parts = text.split()
    if len(parts) != 2 or not all(part.isdigit() for part in parts):
        raise PictureError(f"size '{text}' is not '<width> <height>'")
    width, height = int(parts[0]), int(parts[1])
    if not (1 <= width <= MAX_SIZE and 1 <= height <= MAX_SIZE):
        raise PictureError(f"size {width}x{height} is outside 1-{MAX_SIZE} pixels")
    return width, height


# The colour lines from lines[index] on, into letters: {letter: number}; returns the index after them.
def parse_colours(picture, lines, index, letters):
    while index < len(lines) and lines[index][1].startswith("colour"):
        number, text = lines[index]
        match = COLOUR.match(text)
        if match is None:
            raise PictureError(f"line {number}: '{text}' is not 'colour <letter> <rrggbb>'")
        letter, value = match.groups()
        if letter in (CLEAR, COMMENT):
            raise PictureError(f"line {number}: '{letter}' cannot name a colour: '.' is a clear pixel, '#' a comment")
        if letter in letters:
            raise PictureError(f"line {number}: colour '{letter}' is named twice")
        if len(picture.colours) == MAX_COLOURS:
            raise PictureError(f"line {number}: a picture holds at most {MAX_COLOURS} colours")
        picture.colours.append(tuple(bytes.fromhex(value)))
        letters[letter] = len(picture.colours)
        index = skip_comments(lines, index + 1)
    return index


def parse_rows(picture, rows, letters):
    if len(rows) != picture.height:
        raise PictureError(f"the picture has {len(rows)} rows; its size says {picture.height} rows")
    for row, (number, text) in enumerate(rows, start=1):
        where = f"line {number}, row {row}"
        if len(text) != picture.width:
            raise PictureError(f"{where}: '{text}' is {len(text)} pixels wide, not {picture.width}")
        for letter in text:
            if letter != CLEAR and letter not in letters:
                raise PictureError(f"{where}: '{letter}' is not a named colour")
            picture.pixels.append(0 if letter == CLEAR else letters[letter])


def parse(text):
    lines = [(number, line.rstrip()) for number, line in enumerate(text.split("\n"), start=1)]
    while lines and not lines[-1][1]:
        lines.pop()
    index = skip_comments(lines, 0)
    name = required_header(lines, index, "name")
    if not C_NAME.match(name):
        raise PictureError(f"name '{name}' is not a C name")
    index = skip_comments(lines, index + 1)
    width, height = parse_size(required_header(lines, index, "size"))
    picture = Picture(name, width, height)
    letters = {}
    index = parse_colours(picture, lines, skip_comments(lines, index + 1), letters)
    parse_rows(picture, lines[index:], letters)
    return picture


def to_c(picture, source):
    lines = [f"// Made by tools/picture_build.py from {source}; edit the picture, not this file.",
             '#include "log/picture.h"', "", "static const struct PictureColour colours[] = {"]
    lines += [f"    {{.red = 0x{red:02x}, .green = 0x{green:02x}, .blue = 0x{blue:02x}}},"
              for red, green, blue in picture.colours]
    lines += ["};", "", "static const uint8_t pixels[] = {"]
    for start in range(0, len(picture.pixels), PIXELS_PER_LINE):
        lines.append("    " + " ".join(f"{pixel}," for pixel in picture.pixels[start:start + PIXELS_PER_LINE]))
    lines += ["};", "", f"const struct Picture {picture.name} = {{",
              f"    .width = {picture.width},", f"    .height = {picture.height},",
              f"    .colourCount = {len(picture.colours)},", "    .colours = colours,", "    .pixels = pixels,",
              "};", ""]
    return "\n".join(lines)


def preview_png(picture, scale=8, background=BACKGROUND):
    palette = [bytes(background)] + [bytes(colour) for colour in picture.colours]
    rows = []
    for y in range(picture.height):
        pixels = picture.pixels[y * picture.width:(y + 1) * picture.width]
        row = b"".join(palette[pixel] * scale for pixel in pixels)
        rows += [row] * scale
    return png.encode(picture.width * scale, picture.height * scale, rows, png.RGB)


def main(arguments):
    parser = argparse.ArgumentParser(description="Turns a picture drawn as text into C.")
    parser.add_argument("picture")
    parser.add_argument("output")
    parser.add_argument("--preview")
    parser.add_argument("--scale", type=int, default=8)
    options = parser.parse_args(arguments)
    try:
        picture = parse(Path(options.picture).read_text(encoding="utf-8"))
    except PictureError as error:
        print(f"{options.picture}: {error}", file=sys.stderr)
        return 1
    output = Path(options.output)
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(to_c(picture, Path(options.picture).as_posix()), encoding="utf-8", newline="\n")
    if options.preview:
        Path(options.preview).write_bytes(preview_png(picture, scale=options.scale))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
