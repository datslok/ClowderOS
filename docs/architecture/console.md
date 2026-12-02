# The screen console

Covers: `src/log/console.c`, `src/log/console.h`, `src/log/screen.c`, `src/log/screen.h`, `src/log/font.c`, `src/log/font.h`, `src/log/fonts/`, `src/log/panic_screen.c`, `src/log/panic_screen.h`, `src/log/picture.h`, `src/log/pictures/`, `src/lib/utf8.c`, `src/lib/utf8.h`, `tools/font_build.py`, `tools/test_font_build.py`, `tools/font_lines.py`, `tools/test_font_lines.py`, `tools/picture_build.py`, `tools/test_picture_build.py`, `tools/png.py`

How the kernel draws text on the screen: a grid of cells in RAM, drawn where it differs from what the screen shows, in our own bitmap fonts. It is the log's second console, beside the serial port, until a panic takes the screen for the panic screen (below). Why it is built so, with sources: `docs/research/CONSOLE.md`.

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
- **Moving the screen:** `consoleMoveScreen` (and `screenMove` under it) shifts where the pixels are reached by an offset, as when the kernel maps the framebuffer at an address of its own (`docs/architecture/paging.md`); what the screen shows is unchanged, so nothing is redrawn.
- **Clearing and the cursor:** `consoleClear` blanks every cell in the current colours, puts the cursor at the top left and forgets a half-read UTF-8 character; `consoleMoveTo` sends the cursor to a column and row, kept inside the grid. Both change only the grid, drawn at the next flush.
- **Cost:** a write costs its characters, in RAM; a flush compares every cell and draws the changed ones, 512 bytes each in 8×16. A scroll changes most cells, so it redraws most of the screen (about 20 MB at 3440×1440), once per flush however many rows it moved.

## On the log

`consoleLogWrite`, `consoleLogLevel` and `consoleLogFlush` make a console a log console (`docs/architecture/log.md`), its context the console:

- **Colours by level,** as Managarm's screen: emergency, alert and critical bright red, errors red, warnings yellow, notices white, information grey, debugging dark grey; the background stays near-black.
- **Drawn per pass:** lines go into the grid as they come, and the screen is drawn when the log's pass ends, so a batch of lines (the boot's earlier lines, replayed when the console is added) scrolls and draws once.
- **The kernel's room:** `kernelMain` gives it static grids of `CONSOLE_KERNEL_CELLS`, 8x16 cells on an 8K screen (259,200, about 2 MiB each, 4 MiB of `.bss`), as there is no allocator until phase 2; sized to the screen then.
- **Its font** as `console.font=` chose (`auto`, the default, `8x16`, `16x32`; our own name, as Linux's `fbcon=font:` names Linux's fonts), else by the upright screen's size (`fontForScreen`, below): 8x16 on QEMU's 1280x800, 16x32 on 2560x1440 and the user's 3440x1440.
- **Checked in QEMU** by `boot-screen-test` (1280x800, 8x16) and `boot-screen-large-test` (2560x1440, 16x32), which read the screen back as text in its colours, Norwegian's letters and box drawing included (`docs/architecture/qemu-runner.md`).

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

- **The header:** `name`, the font's C name; `size`, its width and height in pixels, 1-64 each; optionally `lines <light> <heavy> <gap>`, which draws box drawing and block elements (below).
- **A drawn glyph:** a `U+XXXX` line (words after the code point are for the reader), then exactly `height` rows of `width` characters, `#` a lit pixel and `.` an unlit one. Blank lines and lines starting with `#` between glyphs are comments; inside a glyph every line is a row, so a glyph cut short is refused rather than shifting the ones after it.
- **A made glyph:** `U+00C5 A ring = U+0041 U+030A^3`, drawn glyphs laid over each other, each lifted by its `^N` rows: an accented letter from its letter and an accent mark, the mark lifted above a capital. A part may come later in the file (accent marks sit at U+0300 on); lifting a lit pixel out of the cell is refused. One part unlifted is an alias, sharing its glyph: `U+00A0 no-break space = U+0020`. `U+003D =` alone is the equals sign, drawn.
- **Code points ascend**, each a Unicode character (no surrogates, none past U+10FFFF). Every font holds ASCII 32-126 and U+FFFD, the replacement drawn for any character it lacks.

**The script:** `tools/font_build.py` turns each font into C at build time (`build/generated/log/fonts/<name>.c`, a make rule per `src/**/*.font`), so the kernel and the tests share one source and no generated byte is edited by hand. A bad font fails the build with its line number. `--preview <png>` draws every glyph in a grid, `--scale` times (default 4), to check the font by eye:

```
python -I tools/font_build.py src/log/fonts/font8x16.font build/x.c --preview build/font.png
```

**In C** (`src/log/font.h`):
- **The bitmaps:** a `struct Font`'s glyphs are `height` rows of `bytesPerRow` bytes, the leftmost pixel in a byte's top bit, rows padded with zero bits, as Linux's fonts and PSF's.
- **The ranges:** glyphs are found through runs of consecutive code points with consecutive glyphs, each with the index of its first glyph, as FreeBSD's vt fonts; an alias is a run of its own pointing at its target's glyph.
- **The lookup:** `fontGlyph(font, character)` searches the runs by halves (about 9 steps for a few hundred runs) and falls back to U+FFFD's glyph, for any 32-bit value.

**Box drawing and blocks** (`tools/font_lines.py`): U+2500-257F and U+2580-259F, 160 characters, are geometry, drawn from the `lines` header rather than by hand, so they are the same in every font and neighbouring cells' lines meet:
- **Lines:** light, heavy and double, each centred: `lines 1 2 2` in 8x16 puts the light line on row 7 and column 3, the heavy on rows 7-8 and columns 3-4, the double's lines on rows 6 and 9.
- **Joins:** each character is its four arms (up, right, down, left: none, light, heavy or double). A double line's inner corners stay open (╔, ╬); a single line through doubles crosses them (╫), one stopping meets the near line (╟), a single corner joins the far one (╒).
- **The rest:** dashed lines, rounded corners (quarter circles joining the light lines), diagonals, eighths, halves and quadrants, and shades of a quarter, half and three quarters of the pixels.

**Picking the font** (`fontForScreen`): Linux's rule (its fonts.c, `get_default_font`): each font's preference (Linux's: its VGA 8x16 0, Terminus 16x32 -1), less one for every thousand cells past 20,000 it would give. So 1280x800 and 1920x1080 keep 8x16, and 2560x1440 (where Limine's own terminal doubles its font), 3440x1440 and 8K take 16x32. Linux's extra 1000 for a screen under 400 rows with a font of at most 8 rows is the same for both of ours, so it is left out.

## `font8x16`

Our own drawing, 8x16: ASCII, Latin-1, box drawing and blocks, U+FFFD.

- **Rows:** 3-12 hold capitals, digits and ascenders, 6-12 the small letters, 13-14 descenders. Accent marks (U+0300 grave, U+0301 acute, U+0302 circumflex, U+0303 tilde, U+0304 macron, U+0308 diaeresis, U+030A ring, U+0327 cedilla) sit on rows 3-4, above the small letters; lifted 3 rows they sit on rows 0-1, above the capitals; Å's ring is lifted 2 and touches the A.
- **Strokes:** upright strokes are 2 pixels wide and level ones 1, readable at about 110 pixels per inch. Column 7 stays empty, the gap between characters; only `_` and the box drawing fill it.
- **Telling look-alikes apart:** zero is dotted, so it is neither `O` nor Norwegian's Ø; `l` has a tail, `1` a flag and foot, `I` both bars, and `|` runs past the letters.
- **Latin-1:** the accented letters made of a letter and a mark (ì í î ï from the dotless ı, U+0131); æ, ø, ß, þ, ð, Æ, Ø, Þ, Ð and the symbols (£, ©, ½, «, ×, …) drawn; the no-break space and soft hyphen alias the space and hyphen.
- **The replacement:** a question mark cut out of a diamond.

## The panic screen

`src/log/panic_screen.h`: what a panic draws, as Linux's drm_panic, from the top: a blank row, the cat pushing the kernel off a table, a blank row, `KERNEL PANIC!` (drm_panic's words) in bright red, the reason in white, the gap's 3 blank rows (`PANIC_SCREEN_GAP_ROWS`, room for the picture however long the log), then as many of the log's newest lines as fit, in their levels' colours, and one blank row at the bottom. A screen too short for the gap and one log line keeps fewer blank rows.

- **On the console's own grid:** the panic report calls `panicScreenShow` after the call trace, before the end line (`docs/architecture/log.md`). It takes the screen console off the log (`logRemoveConsole`), so no later line draws over it; clears the grid; replays the log onto it from the bottom row (`logReplay`), so the newest lines end at the bottom and older ones scroll off the top; blanks the rows above for the picture and the words; flushes; then draws the picture over its blank rows. Wrapping, UTF-8 and the level colours are the console's own.
- **No lock, no allocation,** as drm_panic: the grids are the kernel's static ones, the replay's record is static.
- **Left out:** the ASCII cat's lines (the report names their range), as the picture stands for them, and the end line, written after the screen leaves the log; the serial port gets both.
- **The picture's size:** the largest whole scale at most a quarter of the screen's height and half its width (`PANIC_SCREEN_PICTURE_HEIGHT_SHARE`, `PANIC_SCREEN_PICTURE_WIDTH_SHARE`): 4 on QEMU's 1280x800 (256x192 pixels), 7 on 2560x1440. Centred across the screen, from the second row. A screen too short for it and one line of the log (`pictureRows + 7` rows) gets none.
- **The reason** is cut to one row, centred; its full line is among the log's.
- **Checked in QEMU** by `boot-panic-screen-test`, which reads back the title, the reason and the call trace's first line in their colours (`docs/architecture/boot-tests.md`).

## Pictures

`src/log/picture.h`: a few colours (at most 15, converted to the screen's pixels once per drawing), each pixel one of them or clear, drawn as text in `src/log/pictures/*.picture` and turned into C by `tools/picture_build.py`, as fonts are (`build/generated/log/pictures/<name>.c`):

```
name panicCat
size 64 48
colour k 121216
...
.....kkk.....
```

A `name`, a `size`, then `colour <letter> <rrggbb>` lines, then the rows: a colour's letter or `.` for clear. `screenDrawPicture` draws it with each pixel a scale x scale square, clear pixels left as they are, and draws nothing unless it is wholly on the screen. `--preview <png>` draws it on the console's background, `--scale` times (default 8). The PNG writer, `tools/png.py`, is shared with the font script.

**The cat** (`panic_cat.picture`, the user's idea): a black Norwegian Forest cat with a ruff, tufted ears, a bushy tail and green eyes, pushing a chip off the edge of a table; 64x48 in 13 colours, grey shine on the fur so a black cat shows on the dark screen.

## `font16x32`

For big screens: begun as `font8x16` doubled by EPX (Scale2x, pixel-art scaling that rounds a diagonal's steps rather than doubling them), the made glyphs' lifts doubled, `lines 2 4 4`. Rows 6-25 hold capitals, 12-25 the small letters, 26-29 descenders; upright strokes are 4 pixels wide. Its glyphs are its own from here on, to redraw by hand.

## Tests

- `tools/test_font_build.py`: parsing, each refusal (width, characters, a short glyph, order, duplicates, surrogates, missing ASCII or U+FFFD, the header), made glyphs (laid over and lifted, aliases, later parts, refusals), the `lines` header, the ranges (an alias breaking a run), the generated C, the preview's pixels and PNG, the command; and that every font in `src/` builds.
- `tools/test_font_lines.py`: all 160 drawn and different, lines centred and reaching the edges, a double corner and cross, single and double joins, arcs meeting the lines, dashes, eighths, quadrants, shades, and twice the size.
- `tools/test_picture_build.py`: colours numbered in order, clear pixels, each refusal (headers, a colour's form, a letter named twice, `.` and `#` as letters, a 16th colour, the rows' count and width, an unnamed letter), the generated C, the preview's PNG, the command; and that every picture in `src/` builds.
- `tests/font_test.c`: the lookup on a small hand-made font (in a run, below, between and past the runs); each font holds every printable ASCII character (only the space blank), Latin-1, box drawing and blocks, the aliases sharing their glyphs, and no two glyphs alike; the font picked for eight screen sizes.
- **A fake screen** (`tests/screen_helpers.h`): pixels in RAM, rows padded past the picture, everything first filled with a marker, so a test sees each pixel written and any write outside the picture; both colour orders.
- `tests/screen_test.c`: colours by the masks (both orders, 5-6-5), a glyph's every pixel and nothing beside it, glyphs and fills at and past each edge, each rotation by Limine's formula, a glyph upright on a turned panel; a picture scaled with its clear pixels left, and not drawn past an edge.
- `tests/console_test.c`: the grid's size and centring, the first fill, nothing drawn before a flush, wrapping, scrolling (cells turned blank drawn too), unchanged cells left alone (a planted mark survives a flush), a grid cut to the room given, too small a screen, UTF-8 and controls, tabs, colours, a turned panel, clearing, moving the cursor, a moved screen drawn at its new address only; as a log console, each level's colour and a real log's lines replayed and drawn.
- `tests/panic_screen_test.c`: the title and the reason centred under the picture, the picture's place, scale and clear pixels, the newest lines in their colours with the skipped ones left out, a long log stopping at the gap, the screen leaving the log, a long reason cut, a screen too short for the picture, and a whole panic report on it.
- `tests/utf8_test.c`: each length and its edges, a character split across calls, each kind of bad byte as one U+FFFD, a sequence cut short keeping the next character.
