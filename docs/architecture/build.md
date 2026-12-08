# Build

Covers: `Makefile`, `src/arch/kernel.ld`, `src/init/main.c` (the kernel's entry), `src/init/version.c` and `src/init/version.h` (its banner), `tools/msys.py`, the toolchain.

## The tools

All from MSYS2's UCRT64 packages, installed with `pacman -S`; MSYS2 is not on the permanent `PATH`, so build commands get the prefix in root `CLAUDE.md`, and the tools find its programs with `tools/msys.py` (on `PATH`, else `C:\msys64\ucrt64\bin`).

| Tool | Version | Package | For |
|---|---|---|---|
| Clang | 23.1.3 | `mingw-w64-ucrt-x86_64-clang` | Both outputs: ELF for the kernel, Windows programs for the tests |
| lld | 23.1.3 | `mingw-w64-ucrt-x86_64-lld` | Linking both |
| LLVM's tools | 23.1.3 | `mingw-w64-ucrt-x86_64-llvm-tools` | `llvm-readelf`, `llvm-objdump` and `llvm-nm`, for the list of calls by pointer |
| GNU make | 4.4.1 | `make` | The build |
| QEMU | 11.1.2 | `mingw-w64-ucrt-x86_64-qemu` | The fake PC the kernel boots in |
| OVMF (EDK2) | QEMU's | in QEMU's package | UEFI firmware for QEMU: `C:\msys64\ucrt64\share\qemu\edk2-x86_64-code.fd`, with `edk2-i386-vars.fd` as its settings store |
| Python | 3.14.8 | `mingw-w64-ucrt-x86_64-python` | `tools/` scripts |

## Two outputs, two rules

| Target | Output | From |
|---|---|---|
| `make kernel` | `build/whisker.elf`, the kernel Whisker | Every `.c` and `.S` (assembly, preprocessed by Clang with the C flags) under `src/`, and the C that `tools/font_build.py` and `tools/picture_build.py` make from each `src/**/*.font` and `src/**/*.picture` in `build/generated/` (`docs/architecture/console.md`) |
| `make boot` | `build/boot/`, the UEFI boot folder: Limine, its settings and the kernel (`docs/architecture/external.md`) | |
| `make tests` | `build/tests.exe` | Every `.c` under `tests/`, with the kernel's folders that run on Windows and the fake ports first on the include path (which and why: `docs/architecture/tests.md`) |
| `make` | All three, and `compile_commands.json` | |
| `make test` | Builds and runs `build/tests.exe` (`TEST_ARGUMENTS=` passes it a filter or `--times`), the format and docs checks, each `tools/**/test_*.py`, then the boot tests | |
| `make boot-tests` | Every boot test in `BOOT_TESTS`, seconds each, 4 at once (`BOOT_TEST_JOBS=1` for one after another), each claiming its place in the window's progress line as it ends (`docs/architecture/boot-tests.md`) | |
| `make boot-test`, `make boot-panic-test`, `make boot-nested-panic-test`, `make boot-panic-screen-test`, `make boot-screen-test`, `make boot-screen-large-test`, `make boot-settings-test`, `make boot-cpu-max-test`, `make boot-double-free-test`, `make boot-double-kfree-test`, `make boot-bad-vfree-test`, `make boot-stress-test`, `make boot-invalid-opcode-test`, `make boot-null-read-test`, `make boot-stack-overflow-test`, `make boot-idt-write-test`, `make boot-write-kern-test`, `make boot-write-ro-test`, `make boot-exec-rodata-test`, `make boot-exec-stack-test`, `make boot-exec-kmalloc-test`, `make boot-exec-vmalloc-test`, `make boot-nokaslr-test`, `make boot-write-per-core-test`, `make boot-smp-test`, `make boot-nr-cpus-test`, `make boot-nosmp-test`, `make boot-nohpet-test`, `make boot-xapic-test`, `make boot-hpet-clock-test`, `make boot-pm-clock-test`, `make boot-nmi-test`, `make boot-nmi-panic-test`, `make boot-nested-nmi-test`, `make boot-stop-test`, `make boot-stop-nmi-test`, `make boot-panic-stop-test`, `make boot-backtrace-test`, `make boot-panic-backtrace-test`, `make boot-mce-poll-test`, `make boot-mce-panic-test`, `make boot-mce-twice-test`, `make boot-mce-intel-test` | One boot test: builds `build/<name>/` and boots it in a hidden QEMU | |
| `make build/programs/<name>`, `make build/programs/<name>_pie` | A Linux program for the boot tests, from `tests/programs/<name>.c` and `start.S`: a static program at lld's fixed addresses, or a static-pie | Clang for `x86_64-unknown-linux-gnu`, freestanding, no libc; `ld.lld -m elf_x86_64` (without `-m`, Windows' lld refuses ELF options), `-z noexecstack`, the pie with `-pie --no-dynamic-linker -z text` |
| `make clean` | Deletes `build/` and `compile_commands.json` | |

**The programs need no relocation:** a static-pie's libc applies its own on Linux, and these have none, so their symbols are hidden (reached relative to the code, not through the GOT) and no pointer is stored in data. A boot test's `_MODULES` list copies them into its folder and adds a `module_path:` and `module_string:` line each to its `limine.conf`.

Source files are found by the makefile, so a new file needs no makefile line. Each object writes a dependency file (`-MMD -MP`), so a changed header rebuilds what includes it.

## `compile_commands.json`, for the editor

Each compile also writes its exact command with Clang's `-MJ` (`build/**/*.o.json`); `make` joins them into `compile_commands.json` at the root (git-ignored), so VS Code's C/C++ extension (pointed at it by a git-ignored `.vscode/settings.json` holding `"C_Cpp.default.compileCommands": "${workspaceFolder}/compile_commands.json"`, each machine's own) sees the kernel's and the tests' own flags per file. Only the current objects' fragments are joined, so a deleted file leaves no stale entry. Clang records its full path, so the editor finds it without MSYS2 on `PATH`.

## Kernel flags, and why

- `-target x86_64-unknown-none-elf`: an ELF file for a bare machine; Clang makes it with no cross-compiler built.
- `-ffreestanding -nostdlibinc -fno-builtin`: no C library exists under a kernel. Only Clang's own freestanding headers (`<stdint.h>`, `<stddef.h>`, `<stdbool.h>`, `<stdarg.h>`) are seen, never Windows' or MinGW's, and Clang does not turn loops into `memcpy` calls behind our back.
- `-mno-red-zone`: an interrupt arriving in kernel code would overwrite the 128 bytes below the stack pointer that the System V ABI lets functions use.
- `-fPIE -fdirect-access-external-data`, linked at `0xffffffff80000000`, the Makefile's `KERNEL_VIRTUAL_BASE`, its one home: given to the linker script by `--defsym` and to both builds' code by `-D`, so the hand-over check compares against the same number. Position-independent, so Limine can slide it within the top 2 GiB (`kaslr: yes` in `src/boot/limine.conf`, `docs/research/KASLR.md`): code reaches everything relative to itself, every symbol directly, never through a GOT. It cost 0.35% more code than `-mcmodel=kernel`.
- `-mno-80387 -mno-mmx -mno-sse -mno-sse2`: the kernel never touches floating-point or vector registers, so switching between programs need not save them on every trip into the kernel.
- `-mretpoline-external-thunk -mindirect-branch-cs-prefix -mfunction-return=thunk-extern`: calls and jumps by pointer, and returns, go through our thunks, rewritten at boot for the CPU (`docs/architecture/retpolines.md`).
- `-fno-stack-protector -fno-stack-check`: no runtime behind them yet.
- `-ffunction-sections -fdata-sections` with `--gc-sections`: unused functions are dropped from the kernel.
- `-std=c23`: `bool`, `nullptr`, `constexpr` and `[[attributes]]` without extensions (`.claude/rules/code-style.md`).
- `-fno-omit-frame-pointer -mno-omit-leaf-frame-pointer`: every function keeps its frame pointer, so a panic can walk its call stack (`docs/architecture/log.md`).
- `-O2 -g`: one build, optimised, with debug information for QEMU's GDB stub. Never `-DNDEBUG` or `-ffast-math`.
- `-Wall -Wextra -Werror`, both outputs: a warning stops the build.

## The banner

`ClowderOS, kernel Whisker 0.1.0 (clang 23.1.3) Nov 26 2026`, `kernelBanner` in `src/init/version.c`, as Linux's `linux_banner`; `/proc/version`'s text once there is one. The version's one home is the Makefile's `VERSION`; the compiler's is Clang's own `__clang_major__` and the rest. The date is the last commit's (`git log -1`), not the build's, so the same code gives the same kernel file byte for byte, as Linux's `KBUILD_BUILD_TIMESTAMP` allows. Linux's `user@host` is left out: no personal information (CLAUDE.md rule 1).

The Makefile writes the two values to `build/generated/init/version_values.h` on every build, but replaces the file only when they change (compared with the shell's own test: MSYS2 has no `cmp`), so a new commit rebuilds `version.c` alone and an unchanged tree nothing.

## Linking

`ld.lld -m elf_x86_64 -nostdlib -pie --no-dynamic-linker -z text -z pack-relative-relocs -z max-page-size=0x1000 --gc-sections -T src/arch/kernel.ld`. A position-independent executable: the addresses stored in data (338 of them) become fixes the loader applies before the kernel runs, packed as RELR (160 bytes) and found through a `PT_DYNAMIC` header; `-z text` refuses any fix in code. Constant tables holding addresses (`.data.rel.ro`) go with read-only data, as nothing writes them after the loader; an assertion refuses a GOT. The linker script puts code, read-only data and writable data in three program headers, each starting on a 4 KB page, so each gets its own page protection (execute, read, read-write); it names each one's bounds for the kernel's own tables (`arch/sections.h`), and the data read-only after init (`.data..ro_after_init`) first in the data, pages of its own (`docs/architecture/paging.md`). `.eh_frame` and notes are discarded. The kernel is linked twice, the second time with the lists of its calls by pointer and returns (`docs/architecture/retpolines.md`).

The test program is linked with `-fuse-ld=lld`, the same linker as the kernel, against MinGW's C library. Its copies of `lib/memory.c` and `tests/memory_test.c` are built with `MEMORY_RENAMES`, so the kernel's `memset` and the rest do not take the place of MinGW's (`docs/architecture/memory.md`).

The kernel, `src/init/main.c`, first loads its own GDT and TSS and the interrupt table (`docs/architecture/interrupts.md`), then logs its banner and `Hello!` at the notice level, as Linux's `start_kernel` logs `linux_banner`, without the `boot:` prefix; they wait in the log's ring until a console starts. Then, in order: it sets up the panic (`docs/architecture/log.md`), starts the serial console and logs the GDT's and IDT's lines, copies Limine's hand-over and logs it (the memory map's size, the screen, the command line, the symbols; `docs/architecture/boot.md`), gives the panic the symbols, applies the settings (`docs/architecture/settings.md`), starts the screen console (`docs/architecture/console.md`) and gives the panic its screen, checks its per-core copy (`docs/architecture/per-core.md`), counts the cores (`docs/architecture/smp.md`), brings up memory: the early allocator and its own page tables, logged (`init/memory.c`, `docs/architecture/memory.md`, `docs/architecture/paging.md`); moves to its own boot stack, where `kernelMainOnOwnStack` switches to its tables, moves the screen console to the screen's new address and logs the switch, seeds the random numbers (`docs/architecture/random.md`) and starts the per-page array, the buddy and `kmalloc` (`memoryStartPages`; `docs/architecture/memory.md`, `docs/architecture/slab.md`), runs the screen test when asked (it waits there, memory's stats its last lines), gives the exceptions their IST stacks, write-protects the data read-only after init, reads ACPI's tables (`docs/architecture/acpi.md`), starts the clock, moves the other cores off the loader's memory and reclaims it (`docs/architecture/smp.md`), starts the interrupts, the timers and the banks' poll, then the other cores, each its own systems (`docs/architecture/smp.md`), then checks COM1's line through the IOAPIC, on another core when there is one (`docs/architecture/apic.md`); then runs a boot test's panic, fault or stress test when asked, writes the boot test's pass code when asked, and halts with interrupts off. Limine's requests are kept by the linker script, and its header is found with `-isystem external/limine-protocol/include`, by the test program's build too.
