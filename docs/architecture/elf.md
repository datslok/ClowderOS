# ELF programs

Covers: `src/lib/elf.c`, `src/lib/elf.h`, `tests/elf_program_test.c`, `tests/elf_stack_test.c`

How a program file's headers are checked before anything of it is loaded, and how its initial stack is built. Both of the file's readers live in `src/lib/elf.c`: the kernel's own symbols (`docs/architecture/symbols.md`) and programs, here. Why each check, with Linux's source and the other kernels': `docs/research/ELF.md`.

## The check

Pure functions on bytes the caller read, so the Windows tests feed them made-up files. Every field is copied out by `lib/bytes.h`'s loads, so nothing need be aligned, and every sum is checked before it is used.

- **`elfCheckHeader(bytes, fileSize, &header)`** reads the first 64 bytes. `-ENOEXEC`, as Linux's `load_elf_binary` and `load_elf_phdrs`: not `\x7fELF`, not x86-64, neither `ET_EXEC` nor `ET_DYN`, entries not 56 bytes, 0 or over 73 of them (Linux's one page), the table not inside the file. Ours too: 64-bit and little-endian, which Linux's handler, built for x86-64's own files, never asks.
- **`elfCheckSegments(&header, table, fileSize, userEnd, &program)`** reads the table the header names into a `struct ElfProgram`: the entry, `AT_PHDR`'s address, whether `PT_GNU_STACK` asks for an executable stack, the largest power-of-two alignment (at least a page), and every `PT_LOAD` as a `struct ElfSegment` (address, file offset, file and memory sizes, rights). It costs a pass over at most 73 entries.

## What is refused

| Check | Error | Whose |
|---|---|---|
| A segment's file part larger than its memory | `-EINVAL` | Linux |
| A segment larger than user space, or its end wrapping | `-EINVAL` | Linux |
| An `ET_EXEC`'s segment or entry at or past `userEnd` | `-EINVAL` | Linux; an `ET_DYN`'s once its base is chosen |
| File offset and address apart within a page (only with a file part) | `-EINVAL` | Linux's `vm_mmap` |
| No `PT_LOAD` | `-EINVAL` | Linux for `ET_DYN`; ours for `ET_EXEC` too, which would fault at its entry |
| A file part not inside the file | `-ENOEXEC` | Ours: its bytes are copied, where Linux maps them and faults later |
| Segments unsorted, or two on one page | `-EINVAL` | Ours, FreeBSD's: Linux lets the later overwrite the earlier |
| A power-of-two alignment over 1 GiB | `-EINVAL` | Ours, FreeBSD's: the base plus it can never wrap |
| `PT_INTERP` | `-ENOEXEC` | Ours until dynamic programs load (`ROADMAP.md`) |

**Allowed, as Linux:** a segment both writable and executable; a `p_align` not a power of two (skipped when counting the alignment); `PT_GNU_PROPERTY`, ignored until shadow stacks.

**`AT_PHDR`** is Linux's: the table's offset seen through the first `PT_LOAD` whose file bytes hold it, not `PT_PHDR`; 0 when none does.

## The initial stack

**`elfBuildStack(&info, buffer, bufferSize, stackTop, &stackPointer)`** lays out what a program's start-up code reads, in a kernel buffer standing for the user addresses just below `stackTop`; the loader copies it in. Pure, as Managarm's: the random bytes and the random shift come in `struct ElfStackInfo`, so tests fix them and check every byte. It costs the strings' bytes.

- **From the top, as Linux's `do_execveat_common` and `create_elf_tables`:** 8 zero bytes; the file name (`AT_EXECFN`), the environment's strings, the arguments' strings, each set copied last first so they lie upward in order; down by the shift (below 8 KiB, `arch_align_stack`) and to 16; `"x86_64"` (`AT_PLATFORM`); the 16 random bytes (`AT_RANDOM`).
- **From the stack pointer up,** 16-aligned: `argc`, `argv`, NULL, `envp`, NULL, then the auxiliary vector in x86-64's order: `AT_SYSINFO_EHDR` (the vDSO, `vdso.md`; no such pair without one), `AT_MINSIGSTKSZ`, `AT_HWCAP`, `AT_PAGESZ`, `AT_CLKTCK` (100), `AT_PHDR`, `AT_PHENT`, `AT_PHNUM`, `AT_BASE`, `AT_FLAGS`, `AT_ENTRY`, the four ids, `AT_SECURE`, `AT_RANDOM`, `AT_HWCAP2`, `AT_EXECFN`, `AT_PLATFORM`, `AT_RSEQ_FEATURE_SIZE` (33), `AT_RSEQ_ALIGN` (64), `AT_NULL`. `AT_SYSINFO_EHDR` joins with the vDSO.
- **No arguments:** an empty `argv[0]`, `argc` 1, as Linux.
- **Every gap zeroed** (the shift, the padding below the random bytes), so no stale kernel byte reaches the program.
- **`-E2BIG` as Linux, from `elfStackMeasure(&info, &size)`,** which `elfBuildStack` calls first: a string over 128 KiB with its `'\0'` (`MAX_ARG_STRLEN`); a count over `0x7fffffff`; strings, the file name's included, plus 8 bytes a pointer over **`elfArgumentSpace(stackLimit)`**: a quarter of `RLIMIT_STACK`, at most 6 MiB, at least 128 KiB (`bprm_stack_limits`). Ours: a stack too big for the buffer, where Linux grows the stack's mapping.
- **The measure** is also the most bytes the stack can take (each 16-alignment counted as 15), so the loader sizes its buffer by it before taking any page (`docs/architecture/exec.md`).
