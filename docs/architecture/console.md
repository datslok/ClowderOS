# The screen console

Covers: `src/log/console.c`, `src/log/console.h`, `src/log/screen.c`, `src/log/screen.h`, `src/log/font.c`, `src/log/font.h`, `src/log/fonts/`, `src/lib/utf8.c`, `src/lib/utf8.h`, `tools/font_build.py`, `tools/test_font_build.py`

How the kernel draws text on the screen: a grid of cells in RAM, drawn where it differs from what the screen shows, in our own bitmap fonts. It is the log's second console, beside the serial port; the panic screen comes in a later stage (`ROADMAP.md`). Why it is built so, with sources: `docs/research/CONSOLE.md`.

## The console

`src/log/console.h`: a `struct Console` on a framebuffer `bootCheck` passed.

```c
consoleInit(&console, &info->framebuffer, &font8x16, cells, shown, capacity);
consoleWrite(&console, text, length);  // into the grid only
consoleFlush(&console);                // onto the screen
```

- **The grid:** as many cells as fit the upright picture, centred, the margins in the background colour. The caller gives the room, two arrays of `capacity` cells (8 bytes each): a screen with more cells gets a centred grid of at most `capacity`, as FreeBSD's vt. Not one cell fitting is `-EINVAL`.
- **Two copies:** `cells` holds the text, its rows a ring, so a scroll moves one index (`firstRow`) and blanks the new bottom row. `shown` holds what the screen shows; `consoleFlush` draws only the cells that differ from it, then records them. The screen is never read back, and an unchanged cell costs one 8-byte comparison.
- **Starting:** `consoleInit` fills the screen with the background, which is what blank cells show, so the first flush draws only the text.
- **Text in:** UTF-8, decoded across calls; `\n` starts the next row, `\r` goes back to column 0, `\t` fills to the next multiple of 8 (at least one space, never wrapping by itself). Bad bytes, other C0 and C1 controls and DEL are U+FFFD, since drawing them as nothing would hide what the text holds. A character the font lacks shows U+FFFD's glyph but is kept as itself.
- **Wrapping:** a full row wraps when the next character comes, so a line exactly as wide as the screen leaves no empty row.
- **Colours:** 16, in the ANSI terminal's order (`CONSOLE_BLACK` to `CONSOLE_WHITE`), our own values picked to read on the near-black background; converted to the screen's pixels once, at `consoleInit`. `consoleSetColours` sets them for the characters after it; a number past 15 is the default (grey on near-black).
- **Cost:** a write costs its characters, in RAM; a flush compares every cell and draws the changed ones, 512 bytes each in 8×16. A scroll changes most cells, so it redraws most of the screen (about 20 MB at 3440×1440), once per flush however many rows it moved.

## On the log

`consoleLogWrite`, `consoleLogLevel` and `consoleLogFlush` make a console a log console (`docs/architecture/log.md`), its context the console:

- **Colours by level,** as Managarm's screen: emergency, alert and critical bright red, errors red, warnings yellow, notices white, information grey, debugging dark grey; the background stays near-black.
- **Drawn per pass:** lines go into the grid as they come, and the screen is drawn when the log's pass ends, so a batch of lines (the boot's earlier lines, replayed when the console is added) scrolls and draws once.
- **The kernel's room:** `kernelMain` gives it static grids of `CONSOLE_KERNEL_CELLS`, 8x16 cells on an 8K screen (259,200, about 2 MiB each, 4 MiB of `.bss`), as there is no allocator until phase 2; sized to the screen then.
- **Checked in QEMU** by `boot-screen-test`, which reads the screen back as text in its colours (`docs/architecture/qemu-runner.md`).

## Drawing

`src/log/screen.h`, on a framebuffer `bootCheck` passed (32-bit pixels on 4-byte boundaries, each colour 1 to 8 bits):

- **Upright coordinates:** a `struct Screen` keeps the upright picture's first pixel and how far one step right and one step down move in memory, so one loop draws every rotation. Turned 90 degrees, upright pixel (x, y) is framebuffer pixel (width - 1 - y, x), as Limine's protocol says; the upright width and height swap at 90 and 270.
- **Colours:** `screenColour` cuts each 8-bit channel to its size and places it at its shift: `0x123456` for red, green, blue on the PC's usual layout.
- **Writing only:** `screenFill` (cut to the screen) and `screenDrawGlyph` (a glyph not wholly on the screen is not drawn) write each pixel once, foreground or background, and read nothing. A pixel at a time; Linux packs pre-coloured pixel pairs into words, worth it only if measuring says so.

## UTF-8

`src/lib/utf8.h`, `utf8Decode` a byte at a time, as the WHATWG Encoding standard's decoder: each bad byte is one U+FFFD. The second byte's range rules out overlong forms (`C0`, `C1`, `E0 80-9F`, `F0 80-8F`), the surrogates (`ED A0-BF`) and characters past U+10FFFF (`F4 90` on); a byte that breaks a sequence gives U+FFFD and is then read afresh, so `E2 82 41` is U+FFFD, `A`.

## Fonts

A font is drawn as text in `src/log/fonts/<name>.font`, so it can be read and changed in any editor:

```
name font8x16
size 8 16

U+0041 A
........
........
........
..###...
.##.##..
```

- **The header:** `name`, the font's C name; `size`, its width and height in pixels, 1-64 each.
- **Each glyph:** a `U+XXXX` line (words after the code point are for the reader), then exactly `height` rows of `width` characters, `#` a lit pixel and `.` an unlit one. Blank lines and lines starting with `#` between glyphs are comments; inside a glyph every line is a row, so a glyph cut short is refused rather than shifting the ones after it.
- **Code points ascend**, each a Unicode character (no surrogates, none past U+10FFFF). Every font holds ASCII 32-126 and U+FFFD, the replacement drawn for any character it lacks.

**The script:** `tools/font_build.py` turns each font into C at build time (`build/generated/log/fonts/<name>.c`, a make rule per `src/**/*.font`), so the kernel and the tests share one source and no generated byte is edited by hand. A bad font fails the build with its line number. `--preview <png>` draws every glyph in a grid, `--scale` times (default 4), to check the font by eye:

```
python -I tools/font_build.py src/log/fonts/font8x16.font build/x.c --preview build/font.png
```

**In C** (`src/log/font.h`):
- **The bitmaps:** a `struct Font`'s glyphs are `height` rows of `bytesPerRow` bytes, the leftmost pixel in a byte's top bit, rows padded with zero bits, as Linux's fonts and PSF's.
- **The ranges:** glyphs are found through runs of consecutive code points, each with the index of its first glyph, as FreeBSD's vt fonts.
- **The lookup:** `fontGlyph(font, character)` searches the runs by halves (about 9 steps for a few hundred runs) and falls back to U+FFFD's glyph, for any 32-bit value.

## `font8x16`

Our own drawing, 8×16, ASCII and U+FFFD so far:

- **Rows:** 3-12 hold capitals, digits and ascenders, 6-12 the small letters, 13-14 descenders. Rows 0-2 are kept for accents (Latin-1 comes with stage 4).
- **Strokes:** upright strokes are 2 pixels wide and level ones 1, readable at about 110 pixels per inch. Column 7 stays empty, the gap between characters; only `_` fills it, so a run of them is one line.
- **Telling look-alikes apart:** zero is slashed (`O` is not), `l` has a tail, `1` a flag and foot, `I` both bars, and `|` runs past the letters.
- **The replacement:** a question mark cut out of a diamond.

## Tests

- `tools/test_font_build.py`: parsing, each refusal (width, characters, a short glyph, order, duplicates, surrogates, missing ASCII or U+FFFD, the header), the ranges, the generated C, the preview's pixels and PNG, the command; and that every font in `src/` builds.
- `tests/font_test.c`: the lookup on a small hand-made font (in a run, below, between and past the runs); `font8x16` holds every printable ASCII character, only the space blank, and no two glyphs alike.
- **A fake screen** (`tests/screen_helpers.h`): pixels in RAM, rows padded past the picture, everything first filled with a marker, so a test sees each pixel written and any write outside the picture; both colour orders.
- `tests/screen_test.c`: colours by the masks (both orders, 5-6-5), a glyph's every pixel and nothing beside it, glyphs and fills at and past each edge, each rotation by Limine's formula, a glyph upright on a turned panel.
- `tests/console_test.c`: the grid's size and centring, the first fill, nothing drawn before a flush, wrapping, scrolling (cells turned blank drawn too), unchanged cells left alone (a planted mark survives a flush), a grid cut to the room given, too small a screen, UTF-8 and controls, tabs, colours, a turned panel; as a log console, each level's colour and a real log's lines replayed and drawn.
- `tests/utf8_test.c`: each length and its edges, a character split across calls, each kind of bad byte as one U+FFFD, a sequence cut short keeping the next character.
