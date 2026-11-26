# Build log: phase 1, part 2

Part of [the build log](../BUILDLOG.md): phase 1 from the console on, the settings, the symbols, the banner and the phase's review. Numbers are as measured then.

---

## Phase 1: Boot and screen, from the console on

### `console-font` (Nov 26, 2026)

- The research first (`docs/research/CONSOLE.md`): Linux, FreeBSD, OpenBSD, NetBSD, Haiku, Managarm, Asterinas and Flanterm read in their sources. All but Haiku keep the text in RAM and never read the screen back; Limine already maps it write-combining.
- Console stage 1: fonts are drawn as text (`src/log/fonts/*.font`, `#` and `.` under a `U+XXXX` line) and turned into C by `tools/font_build.py` at build time, into `build/generated/`, for the kernel and the tests alike; a bad font fails the build with its line.
- Glyphs are found by sorted runs of code points and a search by halves, as FreeBSD's vt fonts; any character the font lacks, or any 32-bit value, gets U+FFFD's glyph.
- `font8x16`, our own drawing: ASCII and U+FFFD, 2-pixel upright strokes, a slashed zero and look-alikes kept apart; checked by eye in the script's `--preview` PNG.
- Seen to fail: the script's tests against a stub, then planted bugs: rows not padded to the byte's top bits (six tests failed), a run's end off by one (`'D'` after `A-C` got `C`'s neighbour), `I` drawn as `T` (the glyphs-all-different test).
- A shell heredoc emptied the new test file once (its write failed half-way on an escape); rewritten with the Write tool, as the tooling notes say.

### `console-draw` (Nov 26, 2026)

- Console stage 2: a `struct Console` keeps the text as a grid of 8-byte cells in RAM, its rows a ring, so a scroll moves one index; a second grid records what the screen shows, and a flush draws only the cells that differ, as FreeBSD's vt and Linux's fbcon redraw. The screen is never read back.
- Drawing (`src/log/screen.c`) works in upright coordinates: the first pixel plus a step right and a step down, so one loop serves the four rotations Limine reports (its `upright_rotation`, now copied from response revision 2). Colours are converted to the screen's masks once.
- The caller gives the grid's room; a bigger screen gets a centred grid, as FreeBSD's. The kernel's own room comes with stage 3.
- UTF-8 decoding in `src/lib/utf8.c`, as the WHATWG Encoding standard's decoder: one U+FFFD per bad byte, overlong forms, surrogates and characters past U+10FFFF refused at the second byte. Controls other than newline, return and tab show as U+FFFD.
- The boot check now also wants the framebuffer's address and pitch on 4-byte boundaries, so every pixel is an aligned word; four older tests near the top of memory moved 3 bytes down to stay aligned, testing the same edges.
- Seen to fail: twelve planted bugs in the rotation's steps, the glyph's edge, the fill's cut, the colour sizes, the deferred wrap, the shown grid, the scroll's blank row, DEL as a control, the E0 bound, re-reading a breaking byte, the revision check and the alignment check, each failed a named test. The first unclamped fill crashed the test program rather than failing a check; replanted narrower, it failed `aFillIsCutToTheScreen`.

### `console-boot` (Nov 26, 2026)

- Console stage 3: the screen is the log's second console. `kernelMain` adds it once the hand-over is read; it replays the boot's earlier lines from the ring and logs `boot: screen console: 160x50 cells of 8x16` in QEMU. Its grids are static, 4 MiB of `.bss` for an 8K screen in 8x16, until phase 2's allocator.
- A log console has two optional hooks: `level`, told each line's level before it, so the screen colours by level as Managarm's does; `flush`, told when a pass ends, so a batch of lines scrolls and draws once rather than per piece.
- The roadmap planned a boot test comparing the screenshot's hash; a hash breaks whenever QEMU or OVMF changes a log line (the memory map's). Instead `tools/screen_check.py` reads QEMU's picture back into text by matching each cell against our font, and a line can be wanted in a colour. Yellow's unequal red and blue catch swapped channels.
- The runner waits for a serial line (`--screen-when`), takes the picture as PPM (no decoder needed) and closes QEMU; `boot-screen-test`'s kernel waits after its lines so the picture can be taken. QEMU's screen is now named, 1280x800, rather than left to its default.
- The log tests' text collector was a `struct Screen`, which now names the drawing layer; renamed `struct Collected`.
- Seen to fail: nine planted bugs. Three only the new boot test can see (the kernel's screen console without its flush hook, warnings in the wrong yellow, red and blue swapped), each caught by it reading the screen; the hooks, the checker's colour and shape matching, and the runner's wait each failed a named test.
- A heredoc-written edit script broke escapes in the runner's tests again; fixed by hand. Edit scripts go through the Write tool, as the notes say.

### `runner-visible` (Nov 26, 2026)

- The user asked to watch a boot live. The hooks block a QEMU started by hand without `-display none` (rule 2), with no exception for the user asking, so the runner gained `--visible`: QEMU's own window, still named `claude-<name>`, the run waiting until the user closes it (`window closed`, exit 0) or 300 s pass (`VISIBLE_TIMEOUT_S`). It runs in the foreground, so no QEMU outlives Claude's step; the hook is unchanged. Rule 2 names the switch.
- Seen to fail: three planted bugs (the window kept hidden, the user's close counted as an error, the visible time limit ignored), each failed a test.

### `console-font-large` (Nov 26, 2026)

- Console stage 4: `font16x32` for big screens, picked by Linux's rule (`get_default_font`'s score): 8x16 stays on QEMU's 1280x800 and on 1920x1080, 16x32 from 2560x1440 (where Limine's terminal also doubles its font), so the user's 3440x1440 gets 215x45 cells.
- The plan said each size drawn on its own. Drawing 16x32's 250 glyphs by hand was not worth the time for a first version: it began as 8x16 doubled by EPX (Scale2x), which rounds diagonals and curves, and is its own file to redraw from here. Its strokes are 4 pixels, a bold look.
- Fonts gained made glyphs (`U+00C5 = U+0041 U+030A^2`: a letter and an accent mark, lifted above a capital) and aliases (the no-break space shares the space's glyph), so Latin-1's 60 accented letters are one line each and no bitmap is stored twice; the ranges now break where glyphs are not consecutive.
- Box drawing and blocks (160 characters) are drawn by `tools/font_lines.py` from three widths in the font's header, as geometry: double lines' open corners, single and double joins, arcs, dashes, shades. The first try placed a crossing line by the wrong axis; a printout of the glyphs showed it before any test was written.
- Zero is now dotted, not slashed: a slashed zero beside Norwegian's Ø reads the same.
- The screen check reads the picture in every font and keeps the one reading most, so it need not know the kernel's rule; the runner's `--screen` sets QEMU's size, and `boot-screen-large-test` boots at 2560x1440. The test screen gains a line of æøå ÆØÅ and box drawing.
- The runner printed a missing screen text with `repr`, which crashed on box drawing in a Windows console, so a planted bug "failed" for the wrong reason; missing texts now print with `ascii()`.
- Seen to fail: eleven planted bugs. Missed at first, each now tested: runs merged across a break in the glyph order (no test had consecutive characters with unconsecutive glyphs), and the runner dropping `--screen` on its way to QEMU (the option's test mocked the run).

### `console-panic` (Nov 26, 2026)

- Console stage 5, the last: the panic screen, as Linux's drm_panic: the cat, `KERNEL PANIC!`, the reason, the newest log lines. The step is done.
- The cat is a black Norwegian Forest cat, the user's choice, drawn by Claude and approved from a preview: 64x48, 13 colours, built from shapes by a throwaway script, then kept as text (`src/log/pictures/panic_cat.picture`). A black cat on a dark screen needed grey shine on its fur.
- The plan said the font script would turn the picture into C too; a picture has colours and no code points, so it got its own script, `tools/picture_build.py`, and the PNG writer moved to `tools/png.py` for both.
- The panic screen is the console's own grid, not a second text drawer: it clears it, replays the log from the bottom row so the newest lines end at the bottom, writes the words over the top rows, then draws the picture over its blank rows. Two console calls came with it (`consoleClear`, `consoleMoveTo`, which escape codes will want too) and `logReplay`.
- Drawn after the call trace and before the end line, as Linux's `vpanic` calls `kmsg_dump` before its end marker; the screen leaves the log first, so the end line does not draw over it. The ASCII cat's lines are left off it, as the picture stands for them.
- The plan's boot test compared a screendump's hash; the call trace's addresses change with every build, so `boot-panic-screen-test` reads the words back instead, and the Windows tests check the picture's pixels.
- With few lines in the log, they sit at the bottom with a gap above them, as drm_panic's "kmsg" screen draws from the bottom up.
- Seen to fail: 17 planted bugs. Missed at first, each now tested: the report's first line left off the panic screen (the test screen showed too few rows to see it) and the cursor's row not clamped (a 2-row ring wrapped row 99 back onto a real one). Removing the `scale == 0` check changed nothing, as a zero scale fills nothing, so the check went.
- A planting script restoring a deleted line with `replace("", line)` put the line at the top of the file; the next build failed on it, the files were repaired, and the script now restores the whole file.
- The docs check read the Makefile a line at a time, so the boot tests' list, now over two lines, lost its second; it joins a line ending in a backslash with the next, as make does (seen to fail first).

### `settings-parse` (Nov 26, 2026)

- The research first (`docs/research/SETTINGS.md`): Linux, FreeBSD, Haiku, Managarm and Asterinas read in their sources. Linux's rules are kept to the letter; FreeBSD's one declaration for both the boot setting and the runtime knob is kept for `/sys` later.
- Settings stage 1: the command line read as Linux's `next_arg` reads it, without writing into the line, so it stays as given for `/proc/cmdline`; values by `kstrtobool`, `kstrtoll`, `kstrtoull` and `memparse`'s rules, in `lib/`.
- `settings/` moved from layer 3 to 2 in `docs/LAYOUT.md`: beside `log/`, the log could not have declared its own settings.
- Sizes are stricter than `memparse`: the whole value, and `-ERANGE` past 64 bits, where Linux saturates or wraps.
- `commandLineHas` now reads words by the same rules, so a switch in quotes or with an underscore counts, as Linux's would.
- Seen to fail: 25 planted bugs. Missed at first: the first `=` against the last (`a=b=c` printed the same either way; the test now checks the name's length). Two checks no test could fail were dead and went: a hex digit after `0x` (Linux refuses the value either way) and a guard on a value of one quote.

### `tests-progress-share` (Nov 26, 2026)

- The user saw the bar at 0% for the whole run, then 100%: the times file kept milliseconds, every test now takes less than one, so all were 0 and the expected total was 0. It keeps microseconds now (the slowest test, 1.3 ms), and with no time expected the bar fills by the tests done.
- Seen to fail: both tests failed on the old code, 0.000 written and an empty bar.

### `settings-apply` (Nov 26, 2026)

- Settings stage 2: `settings/` with typed tables (boolean, integer, size, choice, string, preset), applied in one pass, the last value winning; Linux's messages for refused values; unknown words kept for init by `unknown_bootoption`'s rules and listed as `print_unknown_bootoptions` lists them.
- `unknown_bootoption` read verbatim for the details: `BOOT_IMAGE=` and `kexec` are prefixes; a repeated environment name replaces by name, as `len` is taken before the `=` is put back; past the limits only the panic, no list.
- Problems go out through the caller's report, a format and its arguments, as `settings/` sits below the log: no buffer for a message, and the tests collect them.
- `COMMAND_LINE_SIZE` moved to `lib/command_line.h`, Linux's name, so the hand-over and the settings share it. `commandLineNext` now clears the word at the line's end, so `--` at the end is told from no `--`.
- Expectations made of adjacent string literals were re-split by clang-format on every save; the tests check each reported line through a helper instead.
- Seen to fail: 20 planted bugs. Missed at first: words after init's limit kept (the two words past it had the same length; one is longer now).

### `settings-first` (Nov 26, 2026)

- Settings stage 3, the last: the log's `loglevel=`, `quiet`, `debug` and `ignore_loglevel`, the console's `console.font=`, and the boot tests' four switches, each in its system's table; `kernelMain` applies them after the hand-over is logged and before the screen console. The step is done.
- A command line past 2047 bytes is cut, as Linux cuts it, with a warning Linux does not print; it stopped the boot before.
- `commandLineHas` went: the switches are settings now.
- Clearing the 2 KB `SettingsUnknown` struct made Clang call `memset`, which the kernel does not have (the link failed); `settingsApply` resets its fields one by one. The memory and string functions `docs/LAYOUT.md` plans for `lib/` come with their own research.
- `boot-settings-test` boots with a refused value, a font against the screen's rule and two unknown words, and reads Linux's two messages and the font back from the serial log.
- Seen to fail: 10 planted bugs, one of them in `kernelMain` (the settings never applied: the boot test timed out without `test-exit`).

### `symbols-table` (Nov 26, 2026)

- The research again (`docs/research/LOGGING.md`): Linux's kallsyms (three or four links until the table stops moving addresses, a final check), FreeBSD's and Haiku's loader-given ELF symbol table, Managarm's raw addresses. The user chose the ELF's own table over a linked-in one, keeping data symbols and each symbol's kind for live patching, tracing and modules later.
- Symbols stage 1: `lib/elf.c` reads an ELF64's symbol table as untrusted input, every field a byte at a time; `lib/symbols.c` keeps symbols sorted by address and finds the one holding an address. `ENOEXEC` added, Linux's 8.
- The roadmap's line said a table linked into the kernel; it now says the ELF's own table.
- Seen to fail: 25 planted bugs. Missed at first, each now tested: a magic byte other than the second (one loop now breaks each), the name room's exact edge, a search before the first symbol (it read memory before the array and found nothing by luck: a guard symbol sits there now), a wrapping table end (the old test's wrap landed on garbage that was refused anyway), a section index one past the last (a real string table sits there now), and a link to a section that is not a string table.

### `symbols-panic` (Nov 26, 2026)

- Symbols stage 2, the last: the hand-over asks Limine for the kernel's own file and copies its symbols into `BootInfo` (2,048 symbols and 32 KiB of names until phase 2's allocator); the panic names each frame as Linux's `%pB`. The step is done.
- QEMU's trace: `#0 ffffffff80000d17 runPanicTests+0x47/0x47`, `#1 ffffffff80000bbc kernelMain+0x39c/0x45e`; 121 symbols. The first frame is the case the "less 1" is for: the call to `panic` is `runPanicTests`'s last instruction, so its return address is the next function's first byte.
- The made-up ELF moved from the ELF's tests to `tests/elf_helpers.h`, shared with the hand-over's.
- Seen to fail: 9 planted bugs, one in `kernelMain` (the symbols never given to the panic: the boot test found no names); a missing file left unchecked crashed the test program. Missed at first: the reason not cleared at a later copy (now read after a failed one).


### `roadmap-stick-later` (Nov 26, 2026)

- The USB stick and the first real-PC boot moved from phase 1's end to phase 3's start (the user's choice). Everything so far (the hand-over, the console, the log, settings, the panic) QEMU imitates faithfully; real hardware first differs in phase 3: the board's ACPI tables, the APIC timers, all 16 threads. Phase 1's milestone is now "Hello" in QEMU.

### `hello-banner` (Nov 26, 2026)

- The user, seeing the boot in a window, asked where phase 1's "Hello" was: there was none. Now the first two lines are a banner as Linux's `linux_banner`, `ClowderOS, kernel Whisker 0.1.0 (clang 23.1.3) Nov 26 2026`, and `Hello!`, at the notice level, in white.
- The date is the last commit's, so the same code gives the same kernel file; Linux's `user@host` left out (rule 1). The version's one home is the Makefile's `VERSION`.
- The values' header is rewritten only when they change. The first try compared with `cmp`, which MSYS2's shell lacks: the header was rewritten on every build, so every `make` relinked the kernel; the shell's own test now.
- Later: Steam and glibc refuse a kernel version that looks too old, so `uname` must answer a Linux-like number (phase 14); the banner keeps our own.
- Seen to fail: both boot tests before the code; a planted bug (`Hello!` at the info level, grey) caught by the screen test's colour.

### `docs-review-phase-1` (Nov 26, 2026)

- Phase 1 closed: its heading `(done, Nov 25-26 2026)`, the milestone ticked, phase 2 current; README's status; the OS guide's chapter 1; the build log's phase 1 entries moved to this part.
- A fresh reading of every architecture file against the code (a subagent, not told what to expect) found 20 stale spots, all fixed. The largest: `BootInfo` grew from about 14 KB to about 94 KB with the symbols' room; a refused hand-over panics, not logs; `panicSetup` is called three times; the settings example had the wrong range.
- Moved out of the architecture files: the kernel had 121 symbols on QEMU on Nov 26, 2026 (122 with the banner); Limine's home is GitHub again since Codeberg's copy was archived; QEMU writes PNG screendumps since 7.1; reading a screen picture back took about a second, about 8,000 cells of 128 pixels at 1280x800 in 8x16.
- Stale code comments fixed with them: `kernelMain`'s summary, the hand-over's `-E2BIG` (a long command line is cut), the symbols' count, `.gitattributes` naming a section `CLAUDE.md` no longer has; the runner's usage lacked `--visible` and `--screen`.
- `docs/LAYOUT.md` lists `settings/` among the folders that exist, and `lib/`'s command line and ELF parts.
- Memory notes repeating the repo's code-style and docs rules were deleted.
