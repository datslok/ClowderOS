# Build log

When each roadmap item was built, why, what was measured, and what was tried and dropped, grouped by phase. Numbers are as measured then.

When a roadmap item is ticked off, add its story here in the same branch (at most 10 bullets a branch).

**Parts:** each at most 30 KB; a finished phase moves to its own part when this file would pass its budget.

| Part | Holds |
|---|---|
| [docs/buildlog/phase-0.md](buildlog/phase-0.md) | The planning, and phase 0: foundations |
| This file | Phase 1 on |

---

## Phase 1: Boot and screen

### `docs-check-status` (Nov 25, 2026)

- Docs checks stage 1: README's `**Status:**` line names the same phase as the roadmap's. Each line names the phase done and the one begun, so the highest phase number counts; either file without a status line naming a phase is a problem too.
- Seen to fail: four planted bugs (the first phase taken, never a mismatch, a missing status passing, the check left out of the whole run), each failed a test.

### `docs-check-make-targets` (Nov 25, 2026)

- Docs checks stage 2: every `make` command in a current doc's code spans and fenced blocks names a target of the makefile (its rule lines and `.PHONY` line). Fenced blocks are read here, unlike the other checks: a command written in a skill's block must still run. The real repo passed on the first run.
- The first version read the makefile's `-include` line as a rule and missed the `.PHONY` names; a test now checks the parsed target list directly.
- Seen to fail: eight planted bugs, one per part (`-include` as a rule, `.PHONY` ignored, variable targets kept, fenced blocks skipped, flags as targets, never a problem, left out of the whole run, history docs read), each failed a test.

### `docs-check-links` (Nov 25, 2026)

- Docs checks stage 3: every Markdown link to a repo file, in every doc, points to one that exists, found as GitHub finds it (from the doc's folder, `/` for the root) and in the exact case, since Windows forgives `os_guide.md` and GitHub does not. A link out of the repo is a problem too. The repo's nine links all passed.
- Seen to fail: ten planted bugs (anchors kept, `%20` not decoded, found from the root, case ignored, out of the repo allowed, web links (`https:`, `ftp:`) checked, code read, references skipped, `<>` kept, left out of the whole run), each failed a test.
- The plant script now restores the file in a `finally`: a plant that did not apply had stopped it with a plant still in.

### `docs-check-done-phases` (Nov 25, 2026)

- Docs checks stage 4, the last: current docs and code name no done phase (its roadmap heading ends in `(done)`) in brackets, and future wording ("once built", "until it exists") must name a phase still ahead, so this check finds it when that phase is done. Code is read too: a stub's comment once said "(phase 0)". The repo passed on the first run.
- Its first run flagged its own doc's examples; code spans are now skipped, as in the other checks.
- The list of code files became one function, shared with the report's list of names.
- Seen to fail: twelve planted bugs. Two were missed at first (a capital "Phase", future wording about a done phase out of brackets), which showed gaps in the tests; a test for each now catches them.
- The plant script is now a written file with raw strings: generated through the shell, its escapes broke.

### `roadmap-keep-ticks` (Nov 25, 2026)

- The user wants to see what was checked off: phase 0's fourteen ticked lines are back on the roadmap (from `d1cb986`'s parent), and the docs-review skill now keeps a finished phase's ticked lines instead of cutting them to the branch names.
- The heading now carries its dates, as GameEngine's do (`(done, Nov 25 2026)`); the done-phases check found a done phase only by `(done)` exactly, so a dated heading was added to its test (seen to fail) and the pattern widened.

### `boot-handover-copy` (Nov 25, 2026)

- Hand-over stage 1 (`docs/research/BOOT.md`): the memory map, the direct map's offset, the kernel's addresses, the first framebuffer and the command line are copied into our own `struct BootInfo` at once, since Limine's answers sit in memory the kernel reuses later. The command line was a pointer into that memory before.
- Split in two so the copy is tested on Windows: `limine.c` holds the requests, `limine_copy.c` copies made-up or real answers. The test build now includes `src/boot/` but `limine.c`, and sees Limine's header.
- A memory map past 512 entries or a command line past 2048 bytes (Linux's on x86) stops the boot rather than losing entries or settings; no framebuffer is no error. `src/lib/errno.h` holds Linux's error numbers, three so far.
- `BootInfo` is about 14 KB, kept static: Limine promises only a 64 KB stack. The kernel still links with no `memcpy`, so Clang turned none of the copies into a call.
- Seen to fail: the tests against a stub, then twelve planted bugs. One was missed at first: a colour shift left uncopied, as the fake screen's blue shift was 0; the fake's colours now sit at bits 24, 16 and 8, so no field is 0 by chance.
- The boot test passes: a real Limine 12 hand-over in QEMU copies whole.

### `boot-check-memory-map` (Nov 25, 2026)

- Hand-over stage 2: `bootCheck` drops empty memory map entries, then checks Limine's promises: sorted, nothing past the top of the address space, usable and loader-reclaimable entries whole pages and overlapping nothing, some usable memory. One pass, keeping the furthest end so far. QEMU's real map passes.
- The copy calls it last, so no caller gets an unchecked hand-over, and a made-up hand-over tests the wiring.
- `PAGE_SIZE` got its one home, `src/arch/page.h`; `-EINVAL` and `-ENOMEM` joined `src/lib/errno.h`.
- Stage 1's map-roof test handed over 512 entries with only 3 set, the rest zeros or other tests' leftovers, which the checks refused; it now fills all 512 with valid pages.
- Seen to fail: the tests against a stub, then sixteen planted bugs. One was missed at first: the unsorted test's map also overlapped, so the overlap check caught it; an out-of-order map with no overlap now tests the order alone. Three plants first left a variable unused, which `-Werror` refused; rewritten to keep it used.

### `boot-check-addresses` (Nov 25, 2026)

- Hand-over stage 3: the kernel at its link address, its physical base on a page and inside a kernel region (else its own pages could be handed out as free memory), the direct map's offset in the top half and on a page. Each check its own function; `bootCheck` runs all three. `-EFAULT` joined `src/lib/errno.h`.
- The link address had one home, the linker script; the check needed it too. Now the Makefile's `KERNEL_VIRTUAL_BASE` feeds the linker (`--defsym`) and both builds (`-D`); the kernel's load addresses were checked unchanged with `readelf`.
- Two stage 1 tests' made-up maps had no kernel region at the kernel's address; each now has one.
- Seen to fail: the tests against stubs, then eleven planted bugs, all caught at once. QEMU's real hand-over passes.

### `roadmap-like-gameengine` (Nov 25, 2026)

- The roadmap laid out as GameEngine's, at the user's ask: each phase's `**Milestone:**` at its end, ticked with ✔ once met (what was built in brackets after it), the current phase marked `← current`, finished phases keeping every ticked step. The docs-review skill says the same.
- The phase 0 review had misread the skill's old "cut the finished phase to its milestone and its branch names" as dropping the steps; GameEngine's roadmap shows the steps stay.

### `boot-check-framebuffer` (Nov 25, 2026)

- Hand-over stage 4, the last: a screen the console cannot draw on is dropped, not a stop. RGB at 32 bits, an address, a width and height, each colour 1 to 8 bits inside the pixel, rows at least `width * 4`; sized `pitch * height`, each product and its end checked before computed. The step is done.
- The copy now names the pixel layout ours (`BOOT_PIXELS_RGB` or `_OTHER`), so no Limine number leaves `boot/`.
- The boot test now passes only if the screen was kept: with the screen optional, it could not tell a check refusing QEMU's good screen. A too-strict check planted (7 bits a colour) made it time out; restored, it passes.
- Seen to fail: the tests against a stub, then eighteen planted bugs. Two were missed at first: the wrapped size test's product (height 2^52) was still too big to fit, so the end check caught it (now 2^54, which wraps to 0); and no test had padded rows near the top of memory, so sizing by width passed (one does now).

### `logging-research` (Nov 26, 2026)

- Researched logging and panics in Linux, FreeBSD, Haiku, Managarm and Asterinas (`docs/research/LOGGING.md`); the step split into four stages on the roadmap.
- The panic draws a cat pushing the kernel off a table (the user's idea): ASCII over serial in this step, pixel art on screen with the console, an animated one later.
- Call stacks print raw addresses for now (the user's go): LLVM's symbol tools are not installed with MSYS2's Clang. Names in a table linked into the kernel go on phase 1 before the first real-PC boot.

### `log-format` (Nov 26, 2026)

- Logging stage 1: our own `printf` in `lib/` (`formatText`), C's rules for `d i u o x X c s p %`, the flags `- 0 # +` and space, width and precision (also `*`), `hh h l ll z`; `%p` as Linux's `%px`. Flags `+` and space and the precision were added past the plan's subset under rule 13 (capability, not ease).
- Bounded as `vsnprintf`: always ended, the needed length returned; padding past the buffer counted, not written, so a huge `*` width costs nothing; widths stop growing at `INT32_MAX`.
- The kernel's object has no undefined symbols (`nm -u`): Clang emitted no `memset` or `memcpy` calls.
- Seen to fail: the tests against a stub, then 29 planted bugs. Missed at first: a width too long to count, octal's `#` with a precision, a string read one byte past its precision (now a test with an address that crashes if read); fixed by three checks. One plant was the same code (clamping a negative `*` precision to -1), so the clamp went. `-value` for the most negative number is undefined behaviour no test on this machine can see; the code negates as unsigned.

### `log-serial` (Nov 26, 2026)

- Logging stage 2: the 16550 serial port in `src/log/serial.c`, COM1 at 115200 started first in `kernelMain`; Linux's earlyprintk's order and bounded wait, the OSDev wiki's FIFO setting and loopback check.
- The loopback check sends two opposite patterns (`0xAE`, `0x51`), so a line stuck at one value fails as well as an empty bus (`0xFF`). A transmitter that stays busy for `0xFFFF` polls turns the port off: Linux then writes anyway and pays the wait on every byte.
- A port is a `struct SerialPort`, not hidden state, so COM2 can come later and each test starts fresh.
- The unit tests reach the driver through a fake 16550: `tests/fake` comes before `src` on the test build's include path, so its `arch/io.h` replaces the kernel's and the driver compiles unchanged.
- The boot test now needs the serial port started and `--expect "Whisker: serial port up"` in QEMU's serial log, a new runner option, so the port is checked on QEMU's real 16550 too.
- Seen to fail: the tests against a stub, then 19 planted bugs in the driver, a kernel not writing its line (the boot test: `serial text missing`) and a runner ignoring `--expect`. Missed at first: skipping "interrupts off", since the fake started with them off; the test now starts with them on, as firmware may leave them.
- The roadmap's stage 2 line, written through the shell in `logging-research`, held a real carriage return and line break where `\r` and `\n` were meant; rewritten whole (the docs check did not catch it: a line ending in a backtick is valid Markdown).

### `log-levels` (Nov 26, 2026)

- Logging stage 3: Linux's eight levels with its numbers and console levels (7, quiet 4, debug 10), filtered when printed, not kept; Linux's `[    0.000000] ` prefix and a per-file `LOG_PREFIX`, as `pr_fmt`.
- The ring (`src/log/buffer.c`): 64 KiB of records end to end, an 11-byte header each, the oldest dropped when full; readers keep a cursor, so a console added later replays the boot, as Linux's `CON_PRINTBUFFER`.
- The log is a `struct Log`, the kernel's set up statically, so logging works before any console and tests make their own small ones.
- Time through a `clock_ns` hook, empty until phase 3's clock (rule 8): lines show 0, as Linux's first lines do.
- A console that logs while writing (an interrupt handler, later) neither recurses nor splits a line: the pass over the consoles repeats until no line was added; a console lapped by the ring prints `** N log lines dropped **`, as Linux's.
- Boot stops print why: each failing check records a plain-words reason (`bootRefuse`), as an error code is too coarse (`-EFAULT` covers four checks); a dropped screen logs its reason as a warning. Seen in QEMU with a check broken on purpose: `boot: hand-over refused: no usable memory (error -12)`.
- The boot test now expects the log's own lines (`BOOT_TEST_EXPECT`), so the prefix and the console are checked on QEMU's serial port; QEMU logs 33 memory regions, 204 MiB usable, a 1280x800 screen.
- Seen to fail: the log and ring tests against stubs, then 45 planted bugs. Missed at first, each now tested: a ring overfilled by one byte (it overwrites the oldest record's time), a missing re-entry guard (the test console logged only between lines), the repeated pass (matters only for consoles before the one logging), a console added twice (loops the list), the dropped-lines notice. The reasons were written before their tests; planted wrong reasons showed the tests catch them.

### `log-panic` (Nov 26, 2026)

- Logging stage 4, the last: `panic()` in Linux's order, with Linux's first and last lines, the user's cat pushing the kernel off a table between them, and the call trace. Under `test-exit` it ends QEMU with a new code, `0x30`, which the runner reads as `panicked`. The step is done.
- The walk (`src/arch/frames.c`) reads a frame only between the panic's frame and `kernelMain`'s, aligned, returning into the kernel's code (`kernelCodeStart`, `kernelCodeEnd`, named in the linker script), each caller above its callee, at most 32 frames: Limine promises nothing about `rbp` at entry, and a broken stack must end the trace, not fault in the panic.
- The stack's top is `kernelMain`'s own frame, not its end: a plant moving it there changed nothing, as its words are the loader's, so they are now never read.
- A panic in the panic sends its format unformatted, in one write, straight to the consoles (`logWriteRaw`); as three writes, a console panicking on the first piece cut the line short for the others. `logPanicMode` is Linux's `console_verbose` with `console_flush_on_panic`.
- Three boot tests now, listed in the Makefile's `BOOT_TESTS`, each its own folder and command line: `boot-test`, `boot-panic-test` (a trace two frames deep, through a function kept out of line), `boot-nested-panic-test` (a console that panics on panic lines). The runner's `--want panicked`; the docs check reads `$(BOOT_TESTS)` on `.PHONY` for the targets.
- QEMU's trace, checked with MSYS2's GNU `addr2line`: `#0` in `runPanicTests` (main.c:87), `#1` in `kernelMain`. GNU's `addr2line` and `nm` read the kernel's ELF, so names on the host work today; the research said no tool was installed, as only LLVM's were looked for.
- Clang keeps frame pointers on this target by default (8 pushes in `log.c` with or without the flag, 3 with `-fomit-frame-pointer`), so a plant dropping the flags changed nothing; they stay as the promise.
- Seen to fail: the walker, report and log tests against stubs, then 27 planted bugs in the walk, the report, panic mode, the stack's top, the nested guard, QEMU's exit and the runner. Missed at first: the alignment check, since x86 reads unaligned words and the garbage stopped the walk anyway (a test now plants a valid-looking misaligned frame), and bounds too small for one frame.
- The build log passed its 30 KB: the planning and phase 0 moved to its first part, `docs/buildlog/phase-0.md`, listed in its index; the docs check gives parts the same budget.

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

