# The framebuffer console

How the kernel should draw its log and its panic screen on the framebuffer Limine hands over, from how Linux, FreeBSD, OpenBSD, NetBSD, Haiku, Managarm, Asterinas and Limine's own terminal (Flanterm) do it. Written Nov 26, 2026, before the code; the plan for phase 1's console step.

Tags: **[read]** is stated in a source, **[inf]** is our inference, **[unverified]** was recalled, not read in the source itself.

## Sources

- Linux (github.com/torvalds/linux): `drivers/tty/vt/vt.c`; `drivers/video/fbdev/core/fbcon.c`, `fbcon.h`, `bitblit.c`, `fb_imageblit.h`; `lib/fonts/fonts.c`, `font_8x16.c`, `font_ter16x32.c`; `drivers/gpu/drm/drm_panic.c`, `drm_panic_helper.c`, `drm_draw.c`, `clients/drm_log.c`, `drm_fbdev_shmem.c`, `drm_fbdev_ttm.c`, `sysfb/efidrm.c`; `drivers/video/fbdev/efifb.c`; `include/linux/platform_data/simplefb.h`; `Documentation/fb/fbcon.rst`; commits 39aead8373b3, 50145474f6ef, 7dbc515f5ca4, 6f29e04938bf, 9388ccf69925; docs.kernel.org `arch/x86/pat.html`, kernel.org `v6.8/arch/x86/mtrr.html`.
- FreeBSD (github.com/freebsd/freebsd-src): `sys/dev/vt/vt.h`, `vt_core.c`, `vt_buf.c`, `vt_font.c`, `font/vt_font_default.c`, `hw/fb/vt_fb.c`, `hw/efifb/efifb.c`; `sys/sys/font.h`; `stand/common/gfx_fb.c`; man page vtfontcvt(8).
- OpenBSD: `sys/dev/rasops/rasops.c`, `sys/dev/wsfont/wsfont.c`, `sys/dev/efi/efifb.c`. NetBSD: `sys/dev/rasops/rasops.c`.
- Haiku: `src/system/kernel/debug/frame_buffer_console.cpp`, `blue_screen.cpp`, `font.cpp`, `font_big.cpp`.
- Managarm: `kernel/common/font-8x16.cpp`, `render-text.hpp`; `kernel/thor/system/framebuffer/boot-screen.cpp`, `fb.cpp`; `kernel/eir/generic/framebuffer.cpp`.
- Asterinas: `kernel/core/comps/framebuffer/src/console.rs`, `font.rs`, `framebuffer.rs`.
- Flanterm (github.com/mintsuki/flanterm): `src/flanterm_backends/fb.c`. Limine: `CONFIG.md`, `common/drivers/gop.c`, `common/protos/limine.c`; our vendored `external/limine-protocol/PROTOCOL.md`.
- QEMU: `qapi/ui.json`, `hw/display/edid-generate.c`, `vga-pci.c`, `bochs-display.c`. EDK2: `OvmfPkg/QemuVideoDxe/Initialize.c`, `OvmfPkg/OvmfPkgX64.dsc`.
- Fonts: the PSF formats (aeb.win.tue.nl/linux/kbd/font-formats-1.html), Terminus (terminus-font.sourceforge.net), Spleen (github.com/fcambus/spleen). U-Boot: `drivers/video/Kconfig`, commit 9818a00e.

## What Limine hands over

- **Fields:** address, width, height, pitch in bytes, bits per pixel, the one memory model (RGB), each colour's mask size and shift, the screen's EDID; revision 1 lists the video modes, revision 2 adds `upright_rotation` (0, 90, 180 or 270 degrees clockwise, for panels mounted turned) [read].
- **The mode list is only a list:** UEFI's graphics protocol is gone once the kernel runs, so the mode cannot be changed until we have a GPU driver [read].
- **Which mode:** a `resolution:` line in `limine.conf` if given, else the EDID's native mode at 32 bits, else the firmware's, else 1024×768, 800×600, 640×480 at 32, 24, then 16 bits [read].
- **Pixel formats:** Limine takes UEFI's RGB, BGR and bit-mask formats and skips `PixelBltOnly`, which has no framebuffer; with no usable mode there is no framebuffer at all [read]. BGR (blue at shift 0, red at 16) is by far the most common on PCs and QEMU [unverified].
- **Caching:** the framebuffer is mapped write-combining (PAT entry 5); the rest of the direct map is write-back. Limine's PAT: 0 WB, 1 WT, 2 UC-, 3 UC, 4 WP, 5 WC [read]. Our own page tables (phase 2) must keep that PAT and map the framebuffer with entry 5 [inf].
- **NVIDIA's firmware:** forum reports of NVIDIA's UEFI driver listing only 800×600, 1024×768 and 1280×1024, so a 21:9 native mode may be missing [read, forums only]. Recent cards usually offer the EDID's mode [unverified]. Never assume a size [inf].
- **QEMU:** OVMF's video driver offers 640×480 up to 8192×4320 at 32 bits, as long as it fits the video memory, and puts the EDID's mode first; QEMU's EDID prefers 1280×800 unless `xres`/`yres` are set, and `-device VGA` has 16 MiB by default, so 3440×1440 (19.8 MB) needs `vgamem_mb=32` [read].

## Write-combining, and never reading the screen back

- **Write speed:** Linux's MTRR doc: write-combining "can increase performance of image write operations 2.5 times or more" [read]. Linux commit 9388ccf69925 (bochs, a Sapphire Rapids guest): one framebuffer copy took 0.1748 s uncached and 0.0004 s write-combined, about 400× [read].
- **Reads are slow:** write-combined and uncached memory is not cached for reads. U-Boot: "reading from the frame buffer is very slow because it is uncached" [read]. No kernel source gives a number; 10-100× is the common figure [unverified].
- **So nobody reads it**, except Haiku [read]:

| System | How it avoids reading the screen |
|---|---|
| Linux fbcon | Since 2020 always `SCROLL_REDRAW`: the cell grid moves in RAM, `fbcon_redraw` repaints only cells that differ from the old cell at that place; "soft copyarea" (reading the screen) never used [read] |
| Linux DRM | A shadow framebuffer in RAM; only damaged rectangles are copied out, row by row; deferred I/O flushes every 50 ms [read] |
| FreeBSD vt | One dirty rectangle per window; each cell compared with what is already drawn (`vd_drawn`, fore- and background), only differing cells drawn [read] |
| OpenBSD rasops | `RI_WRONLY` ("avoid framebuffer reads"): a backing store of cells; with `RI_VCONS` a scroll redraws only cells whose character or attribute changed [read] |
| NetBSD rasops | A pixel shadow in RAM; each changed row copied out [read] |
| Managarm | No grid: every flush re-renders the tail of the log ring [read] |
| Asterinas | A whole-screen pixel shadow; a scroll rewrites the whole screen [read] |
| Flanterm | A grid of what is on screen and a queue of changed cells; a change equal to the grid is dropped [read] |
| Haiku | Draws straight on the screen and moves rows in it; its debugger turns scrolling off, "scrolling is usually too slow", wrapping to the top instead [read] |

## The text grid

- **Linux:** a `u16` per cell, the glyph in the low 8 bits (9 for 512-glyph fonts), the attribute in the high byte; a separate optional `u32` grid keeps each cell's full Unicode character [read].
- **FreeBSD:** `term_char_t` cells with 500 rows of history; the "already drawn" arrays are static, sized for 4096×2400 at 8×16, 76,800 cells; a bigger screen is centred in that area [read].
- **OpenBSD's EFI console:** a static store of 160×160 cells, the text centred [read].
- **Flanterm:** 12 bytes a cell, plus a queue entry and a pointer, about 52 bytes a cell [read, arithmetic ours].
- **Scrollback:** Linux removed fbcon's in 5.9 (commit 50145474f6ef): "nasty small special cases that nobody really is willing to fight" [read]; the trigger was a memory-corruption bug when resizing with scrollback, CVE-2020-14390 [unverified].

## When to draw

- **FreeBSD:** redraws at 25 Hz (`VT_TIMERFREQ`), every 40 ms, because drawing each log line at once "really slows down the system"; the timer stops when nothing changed and starts again on new text, so an idle screen costs nothing [read].
- **Linux DRM:** 50 ms deferred I/O [read]. **Flanterm, Managarm:** draw at once, on each write [read].
- **Panics:** FreeBSD switches to the console, redraws everything and draws at once; a panic inside a redraw returns from it at once (`inside_vt_flush`). Managarm's redraw repeats until no urgent flush interrupted it, with a generation counter [read].

## Drawing a glyph

- **Linux:** packs a run of glyphs into one bitmap and makes one blit call for the run; the blitter turns glyph bits into pixels through a 4-entry table of pre-coloured pixel pairs and writes whole aligned words [read].
- **Measured, Linux commits 7dbc515f5ca4 and 6f29e04938bf** (i7-4790, 1920×1080): filling a rectangle in RAM went from 166,603 cycles to 26,586, faster than the 41,012 of the I/O-memory version; a glyph blit from 35,944 to 25,934, by hoisting work out of the loop [read].
- **FreeBSD:** one pixel at a time, tests bit `0x80 >> (x % 8)`, writes 1-4 bytes per pixel; Managarm writes a whole scanline of a run of characters at once [read].
- **Colours:** drm_panic converts each colour to the screen's format once per screen, fills the background, then writes only foreground pixels [read]. Linux's simple formats: 16-bit 565 and 555, 24-bit, 32-bit with 8 or 10 bits a colour [read].
- **Attributes, Linux:** underline sets the last 1 or 2 rows; bold is `c | (c >> 1)`; reverse is `~c` [read].
- **Rotation:** Linux's `fbcon=rotate:` (0-3) and Flanterm both rotate [read].

## Fonts

| Font | Sizes | Licence |
|---|---|---|
| Linux built in | VGA 8×8, VGA 8×16, 6×11, 7×14, SUN 8×16, SUN 12×22, 10×18, Terminus 10×18 and 16×32, 4×6, 6×10, 6×8 and others; 256 glyphs each [read] | GPL-2.0 |
| FreeBSD | Terminus 8×16, 2331 glyphs, a normal and a bold set [read] | BSD-2 |
| OpenBSD | Spleen 5×8, 6×12, 8×16, 12×24, 16×32, 32×64 [read] | BSD-2 [unverified] |
| Haiku | 6×12 and 12×24 [read] | |
| Managarm | The VGA 8×16, ASCII 32-127 only [read] | |
| Asterinas | 8×8 from the `font8x8` crate [read] | |
| Flanterm | The Toshiba 8×16 VGA font, 256 glyphs, 9×16 cells [read] | |
| Terminus | 6×12 to 16×32 in 9 sizes, bold too, 1356 glyphs [read] | OFL 1.1 |

**Choosing the size by screen:**
- **Linux:** each font scores its preference, +1000 if (screen under 400 rows) equals (font at most 8 rows), and, when `(columns × rows) / 1000 = r > 20`, minus `r - 20`. On 3440×1440, 8×16 gives 430×90 cells (r = 38, score 1982) and 16×32 gives 215×45 (r = 9, score 1999), so Linux picks 16×32 if it is built in [read; scores ours].
- **OpenBSD:** a 32-wide font from 3840 pixels, 16 from 1920, 12 above 960, else 8 [read].
- **Haiku:** 6×12 up to 1920×1080, 12×24 above [read].
- **FreeBSD's loader:** aims at 16 "dp" from the EDID's pixels per inch (`16 × ppi / 160`, ×2), never below 8×16 from 4096×2400 [read].
- **Limine and Flanterm:** 8×16 scaled 2× from 2560×1440, 4× from 5120×2880 [read].
- **Our screens** [inf]: about 110 pixels per inch, so 16 pixels high is 3.7 mm (about 10 pt), small but readable; 32 is 7.4 mm.

**Formats:**
- **PSF2:** a 32-byte header (magic `72 b5 4a 86`, glyph count, bytes per glyph, height, width), rows padded to bytes, an optional UTF-8 table mapping characters to glyphs [read]. PSF1: always 8 wide, 256 or 512 glyphs [read].
- **In kernels:** Linux's fonts are C arrays, one hex byte per row, a comment per glyph [read]. FreeBSD's `VFNT0002` file holds glyphs plus sorted runs of Unicode characters per glyph, looked up by binary search; `vtfontcvt` builds it, or C source, from BDF or Unifont's `.hex` [read].
- **Scaled or drawn:** a 2× copy of 8×16 is free in code but blocky; a 16×32 drawn on its own has smooth curves [inf].
- **What a console needs:** ASCII 32-126 and a replacement glyph first; then Latin-1 (æ, ø, å), box drawing (U+2500-257F) and blocks (U+2580-259F) for text programs like htop [inf].

## The panic screen

- **drm_panic (Linux 6.10 on):** a hook on the log's panic dump; takes the screen the driver stored at boot through `get_scanout_buffer`, with only a trylock (it draws nothing rather than wait), no allocation ("It is unwise to allocate memory in the panic callback"); tearing "is not an issue" [read].
- **Its screens** (`drm.panic_screen=`) [read]:
  - "user": "KERNEL PANIC!", "Please reboot your computer.", the reason, centred, with the boot logo or a 7-line ASCII Tux from cowsay, drawn only where it does not cover the message.
  - "kmsg": the newest log lines, bottom to top.
  - "qr_code": the log compressed into a QR code, in Rust.
- **Its colours:** white on black by default, set at build time [read].
- **FreeBSD:** draws the console's text over any picture on a panic [read]. **Haiku:** its debugger on screen, paged ("Press key to continue") [read].
- **drm_log:** Linux's simple log client never scrolls; it wraps to the top and clears the next two lines as a gap [read].

## Testing

- **Screendumps:** QMP's `screendump` writes PPM, or PNG since QEMU 7.1 [read]; our runner already asks for PNG.
- **Exact pixels:** a fixed font, no smoothing and a fixed screen size make the picture deterministic, so a test can compare exact pixels or a hash [inf]. Linux's DRM unit tests compare exact buffers [unverified].
- **On Windows:** a framebuffer in RAM, both colour orders and a padded pitch, checked pixel by pixel [inf].

## The plan

**What it costs:** each character written costs drawing its cell once (16×32 pixels, 2 KiB written); a scroll costs repainting the cells that changed, at most the whole screen (19.8 MB at 3440×1440, about 2 ms at 10 GB/s [inf]); the screen is never read. Nothing runs while nothing is logged. Memory: the cell grid plus the "drawn" copy, about 16 bytes a cell (38,700 cells at 3440×1440 and 8×16, 600 KiB).

**What we copy:**
- **A console on the log:** the screen plugs into the log as a second `LogConsole`, so it replays the boot's lines from the ring when it starts, as the serial port did.
- **A cell grid in RAM:** each cell a Unicode character and its colours, the rows a ring so a scroll moves one index; a second grid of what is on screen, as FreeBSD's `vd_drawn` and Linux's redraw, so only cells that differ are drawn. The screen is never read.
- **Sized by the screen:** the grids static for now, sized as FreeBSD's for the largest screen we draw on (8×16 cells on 7680×4320: 259,200 cells, about 4 MiB of `.bss`); a bigger screen is centred. Sized to the screen once phase 2 has an allocator.
- **Drawing:** a cell's rows from the glyph's bits, each colour converted to the screen's masks once, whole 32-bit pixels written row by row; only 32 bits per pixel, as the boot check already demands. `upright_rotation` honoured.
- **Text in:** the log's bytes decoded as UTF-8 into the grid; a bad sequence becomes U+FFFD; `\n` and line wrap only. Escape sequences (colours, cursor moves) come with the terminal programs need, after phase 5.
- **Colours per level,** as Managarm: errors red, warnings yellow, the rest light grey on near-black.
- **When:** drawn at once on each flush, a batch of lines scrolling once. FreeBSD's 25 Hz redraw, stopped when idle, waits for the clock (phase 3).
- **Our own font:** two sizes, 8×16 and 16×32, each drawn on its own; written as readable text (rows of `#` and `.` under each character's code point) and turned into a C array at build time by a tested script; glyphs looked up by sorted runs of code points, as FreeBSD. ASCII and U+FFFD first, then Latin-1, box drawing and blocks.
- **Choosing the size:** Linux's scoring rule; `console.font=` comes with the settings step.
- **The panic screen:** drawn straight on the framebuffer stored at boot, no lock, no allocation; a dark background, the pixel-art cat pushing the kernel off a table (written as text with one letter per colour, turned into C by the same script), the reason, then as many of the newest log lines as fit, as drm_panic's "kmsg". The serial port keeps its ASCII cat.
- **Tests:** on Windows, drawing into a RAM framebuffer in both colour orders with a padded pitch, checking pixels; the font script's own tests; a boot test at a fixed size (`-device VGA,xres=...`) whose screendump is compared against a committed hash.
