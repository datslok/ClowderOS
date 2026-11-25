# The boot hand-over and the boot test

Covers: `src/boot/`, `src/arch/io.h`, `src/lib/command_line.c`, `src/lib/command_line.h`

What the kernel gets from Limine, and the switch that lets a boot in QEMU end with a pass code. Phase 1 grows the hand-over (memory map, framebuffer); its shape stays.

## The hand-over

`src/boot/boot.h` is the kernel's whole view of its boot loader, so the loader can be swapped (CLAUDE.md, Decisions); `src/boot/limine.c` answers it and is the only file including Limine's header (the docs check enforces it, `docs/architecture/docs-check.md`).

| Function | Gives |
|---|---|
| `bootRevisionSupported()` | Whether Limine complies with the protocol revision asked for |
| `bootCommandLine()` | The kernel's command line, the `cmdline:` of its `limine.conf` entry; `nullptr` when there is none |

**Requests:** the kernel leaves structures in its image that Limine finds and answers before jumping in (`external/limine-protocol/PROTOCOL.md`). They sit in the sections `.limine_requests`, between a start marker (`.limine_requests_start`) and an end marker (`.limine_requests_end`); `src/arch/kernel.ld` keeps all three (`KEEP`), as nothing in the kernel refers to them and `--gc-sections` would drop them. Each is `volatile`, since Limine writes the responses behind the compiler's back.

**Base revision 6**, the newest; 0 to 5 are deprecated. Limine 12 refuses a revision it does not know, and sets the tag's last value to 0 when it complies.

## The command line

`commandLineHas(commandLine, word)` in `src/lib/command_line.h`: whether a word is on the command line, whole, the line split at white space as Linux splits its own. `test-exit2`, `no-test-exit` and `test-exit=0` are not `test-exit`. In `lib/`, it needs no hardware, so `tests/command_line_test.c` tests it on Windows (the test program builds `src/lib/`, `docs/architecture/tests.md`).

The kernel's settings come to the command line in phase 1, each in one named place (CLAUDE.md rule 9); `test-exit` is the first, `TEST_EXIT_SETTING` in `src/init/main.c`.

## The boot test's switch

With `test-exit` on the command line, `kernelMain` writes the pass code `0x10` to port `0x501`, QEMU's `isa-debug-exit`, which ends QEMU with status `0x21`; the runner reports `passed` (`docs/architecture/qemu-runner.md`). Without it, nothing is written: on a real PC, port `0x501` may belong to another device. Only `build/boot-test/`'s `limine.conf` has the switch (`docs/architecture/external.md`).

Port I/O is `portWriteByte` in `src/arch/io.h`: x86's `outb`, inline.

The device answers a two-byte range, `0x501` and `0x502` (its default size), so a write to `0x502` also ends QEMU.

## Cost

At boot, one scan of the command line; nothing after.
