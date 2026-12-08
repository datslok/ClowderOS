# Loading programs

Covers: `src/proc/`, `tests/exec_test.c`, `tests/exec_layout_test.c`, `tests/programs/`

How a program file becomes a space a thread can start in, as Linux v6.12's `load_elf_binary` and `do_execveat_common` do it. Its headers are checked first (`docs/architecture/elf.md`); why each number is what it is, with Linux's source: `docs/research/ELF.md`.

## The load

**`execLoad(&context, file, fileSize, &arguments, &image)`** (`src/proc/exec.h`) checks the file, picks the layout, measures the stack, makes the space with the program and the vDSO in it (`vdso.md`), then fills the stack, whose auxiliary vector tells where they went. The image holds the space (one reference, the caller's), the entry and the stack pointer; the caller starts the thread (`userThreadCreateOn`), as `src/syscall/` sits above `src/proc/`. Pure: memory, random words and buffers come through `struct ExecContext`, so the Windows tests run it on fake pages.

- **Nothing taken before it can fail cheaply:** the headers, the layout and the stack's size (`-E2BIG`) are settled, its buffer had, before any page is.
- **The stack first,** as `setup_arg_pages`: a region growing down (`address-spaces.md`), what the exec put there plus 128 KiB, within the stack limit, writable, executable only when `PT_GNU_STACK` asks. Only the pages the exec filled are mapped; the rest come on first touch, and the stack grows past the region up to the process's limit. Past `RLIMIT_AS`, the strings are `-E2BIG`, the room `-EFAULT`, a segment `-ENOMEM`. A segment over it is `-EEXIST`, as Linux's `MAP_FIXED_NOREPLACE`.
- **Each segment's region** with its rights (`PF_W` writable, else read-only; `PF_X` executable, else no-execute), the pages holding its file bytes mapped and filled through the kernel's view (`addressSpaceCopyIn`), so a code page is never writable to the program. The bss past them comes on first touch, as Linux's anonymous mapping for it.
- **Whole file pages, as Linux maps them:** the bytes before a segment on its first page, and after it on its last, come from the file too, except after a file part followed by a bss, which `padzero` clears. Past the file's end they stay zero, where Linux's touch would be `SIGBUS`.
- **Not mapped:** a segment with no rights, Linux's `PROT_NONE` mapping, which faults when touched: its region is kept, so nothing is placed over it. One of no size makes nothing.
- **The space keeps** mmap's base, its bottom-up fallback's (`mmapLegacyBase`: a third of user space, page-aligned, plus the same random shift upward, Linux's `mmap_legacy_base`), the break (`mmapBase`, `startBrk`, `brk`), and whether it was randomized (`randomize`, Linux's `PF_RANDOMIZE`, for `MAP_32BIT`'s start), for `brk` and `mmap` (`mmap.md`).
- **On an error** every buffer, page and table is given back, and `image.space` is null.

**Cost:** the pages holding the file's bytes and the stack's contents, and the bytes copied: it grows with the program's file, not its bss or stack room. Mapping file pages from the page cache replaces the copy once files exist (`ROADMAP.md`).

## The layout

**`execPickLayout(&program, stackLimit, randomize, words, &layout)`** is Linux's arithmetic on random words given by the caller, so the tests fix them (`tests/exec_layout_test.c`, values from a script running Linux's formulas).

| Part | Where | Linux's |
|---|---|---|
| Stack top | User space's end (`(1 << 47) - 4096`), down by up to `0x3fffff` pages (16 GiB), then by up to 8 KiB, 16-aligned, rounded up to a page | `randomize_stack_top`, `setup_arg_pages`' `arch_align_stack` |
| mmap base | Below a gap of the stack limit, the stack's randomization and a 1 MiB guard (unless the sum wraps), kept between 128 MiB and 5/6 of user space; down by up to 2^28 pages | `mmap_base`, `arch_mmap_rnd` |
| Static-pie | Its page-aligned span just below the mmap base, rounded down to its alignment; `-ENOMEM` below 64 KiB | Top-down search at bias 0 (no 2 MiB file alignment yet) |
| Break | The highest segment end, page-aligned; with randomization a page more (a static-pie's at `ELF_ET_DYN_BASE` instead), then up to 1 GiB on | `arch_randomize_brk`, `randomize_page` |

The stack's tables move by another shift under 8 KiB (`elfBuildStack`), and `AT_RANDOM`'s 16 bytes are two more words. **`norandmaps`** on the command line (`src/proc/kernel_exec.c`, Linux's `randomize_va_space` 0) uses no word: the stack at the top, mmap's base 128 MiB below it, no shift, the break right after the bss.

## The kernel's context

`execStart(&spaces)` at boot fills the context every load uses (`execKernelContext()`): user memory, the running core's ChaCha20 generator with interrupts off, buffers from kmalloc up to its largest class and vmalloc past it (Linux's `kvmalloc`), and the auxiliary vector's values:

- `AT_HWCAP`: CPUID leaf 1's EDX, Linux's `ELF_HWCAP`.
- `AT_HWCAP2`: `HWCAP2_FSGSBASE` (2) where FSGSBASE is on, else 0 (`segments.md`).
- `AT_MINSIGSTKSZ`: 2048, Linux's `MINSIGSTKSZ`, until signals give the frame's size (`ROADMAP.md`).
- The ids: 0, until processes have credentials.

## The boot test

`boot-elf-test` (`test-elf`, `init/user_tests.h`) loads two Limine modules and runs each on CPU 1: `tests/programs/stack_check.c`, built by Clang for Linux without a libc (`docs/architecture/build.md`), as a static program and as a static-pie, the second loaded twice. Each checks its registers (zero), flags (`0x202`), stack alignment, arguments, environment, the auxiliary vector's order and values against its own headers, entry and CPUID, its data and bss, and 100 KiB of stack room; it exits by `exit_group` with the number of the first check failing (`tests/programs/start.S`). The kernel checks the two static-pie loads differ and lie below their stacks. Then `tests/programs/hello.c`, a static "hello world": `write`'s refusals as Linux's (a closed fd, all-ones as the fd, page 0, a kernel address, a range wrapping), a zero-length write, then `Hello, world!` on fd 1, which the boot test finds on the serial log before the kernel's line. Last `tests/programs/lazy_memory.c`: a 4 MiB bss read (the zero page) then written, a `write` from a bss page never touched (one NUL byte, the kernel's copy faulting it in), a 4 MiB array on the stack touched lowest byte first; it prints its line, then recurses 64 KiB a frame until the kernel refuses to grow the stack past 8 MiB, and the boot test expects its end by `SIGSEGV`. Then `tests/programs/mmap_check.c`: two mappings, the second just below the first and both below the stack, zeroed and keeping what is written; a hint taken; a `MAP_FIXED` page over the middle giving a new zeroed page, its neighbours kept; `MAP_FIXED_NOREPLACE`'s `-EEXIST`; `mmap`'s and `munmap`'s `-EINVAL` and `-EBADF`; `MAP_32BIT` between 1 and 2 GiB; 1 TiB refused by the overcommit guess, then mapped with `MAP_NORESERVE`, its two ends touched and unmapped; `MAP_POPULATE`'s pages zero. It prints its line, reads a page it unmapped, and the boot test expects `SIGSEGV`. Last `tests/programs/brk_check.c`: `brk(0)` a page-aligned break, refused below it; grown, zeroed and keeping what is written; shrunk and grown again, the page given back fresh; 1 TiB refused; a page kept free below a `MAP_FIXED_NOREPLACE` mapping above the heap; shrunk to its start, then a read of that page and `SIGSEGV`. Then `tests/programs/mprotect_check.c`: the refusals; a page read-only, then out of reach, for the kernel's copies too, then writable again with its bytes; the zero page never made writable; code written, made executable and run; 1 TiB reserved, opened a page at a time but not whole; then a write to a page it made read-only and `SIGSEGV`. Then `tests/programs/madvise_check.c`: the refusals, pages zero again once dropped (600 at once too), shared memory kept, a hole skipped, pages mapped ahead. Then `tests/programs/mremap_check.c`: the refusals; a block shrunk and grown back in place; 1600 pages, then 3, moved with every page's number; a page moved onto another, then away with its old region left, zero; then a read where a block was before it moved and `SIGSEGV`. Then `tests/programs/limits_check.c`: its stack limit read and raised, by 0 and by its ID; the refusals; mappings and the heap refused past `RLIMIT_AS` and `RLIMIT_DATA`; 12 MiB of stack under a 16 MiB limit; then 14 MiB under one of 13 and `SIGSEGV`. Then `tests/programs/rseq_check.c` (`rseq.md`). Then `tests/programs/arch_prctl_check.c` (`segments.md`) and `tests/programs/clock_check.c` (`clock-calls.md`). After `hello` come `tests/programs/startup_check.c` (`writev`, `getrandom` and `set_robust_list`, above all where a page is missing; its line written in 1024 segments) and `tests/programs/hello_libc.c`, an ordinary `printf` linked with musl and, on a PC that keeps it, glibc (`external.md`). The programs share their system call wrappers (`tests/programs/syscalls.h`).
