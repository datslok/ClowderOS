# Loading ELF programs

How a kernel checks a program file, places its segments and builds the stack a new program starts on: Linux v6.12 to the letter (`fs/binfmt_elf.c`, `fs/exec.c`, `arch/x86`), and how FreeBSD, Managarm, Asterinas and Haiku arrange theirs. [read] is seen in source; [unverified] is not.

## Linux: the checks

- **The header** (`load_elf_binary`), each `-ENOEXEC` [read]: the magic (`memcmp(elf_ex->e_ident, ELFMAG, SELFMAG)`), `e_type` neither `ET_EXEC` nor `ET_DYN`, `elf_check_arch` (`e_machine == EM_X86_64` on x86-64), a file without `mmap`. No check of `EI_CLASS`, `EI_DATA` or `EI_VERSION` on this path.
- **The program headers** (`load_elf_phdrs`): `e_phentsize != sizeof(struct elf_phdr)` (56), or the table's size 0, over 65536 or over `ELF_MIN_ALIGN` (4096, so at most 73 headers): `-ENOEXEC` [read]. A short read fails the same way, as `load_elf_phdrs` returns NULL [read].
- **Each `PT_LOAD`** while mapping: `BAD_ADDR(k) || p_filesz > p_memsz || p_memsz > TASK_SIZE || TASK_SIZE - p_memsz < k` is `-EINVAL` [read]. `p_offset` and `p_vaddr` must agree within a page, or `vm_mmap` refuses with `-EINVAL` (`offset_in_page(offset)`) [read]. An `ET_DYN` with no `PT_LOAD` is `-EINVAL`, and so is an entry at or past `TASK_SIZE` [read].
- **Not refused:** overlapping or unsorted `PT_LOAD`s. The first of an `ET_EXEC` is mapped `MAP_FIXED_NOREPLACE` (`-EEXIST` over a mapping), later ones `MAP_FIXED`, silently over earlier ones [read]. A `p_align` not a power of two is skipped by `maximum_alignment` [read]. Segments past the file's end are mapped; touching them is `SIGBUS` [unverified].
- **`PT_INTERP`:** `p_filesz` over `PATH_MAX` or under 2, or no final NUL: `-ENOEXEC`; the loader's open error passed on; a bad loader `-ELIBBAD` [read].
- **`PT_GNU_STACK`:** `PF_X` asks for an executable stack, else not; absent, the default, which on x86-64 is not executable [read; the default unverified].
- **`PT_GNU_PROPERTY`:** parsed only with `CONFIG_ARCH_USE_GNU_PROPERTY` (x86's shadow stack, IBT); a note over 1 KiB, a bad name or type, unsorted properties: `-ENOEXEC` [read].

## Linux: mapping

- **Rounding** (`elf_map`): `size = p_filesz + ELF_PAGEOFFSET(p_vaddr)`, `off = p_offset - ELF_PAGEOFFSET(p_vaddr)`, the start rounded down, the size up; `MAP_PRIVATE` [read]. Rights straight from the flags: `PF_R`, `PF_W`, `PF_X` to `PROT_READ`, `PROT_WRITE`, `PROT_EXEC`; read-write-execute is allowed [read].
- **The bss** (`elf_load`): `padzero` zeroes from the file's end to the page's; its error counts only on a writable segment (`if (padzero(zero_start) && (prot & PROT_WRITE)) return -EFAULT;`). The pages after are anonymous (`vm_brk_flags`); a segment with `p_filesz == 0` is anonymous whole [read].
- **The break:** the highest `p_vaddr + p_memsz` plus the bias, page-aligned, is `start_brk`. With randomization a static-pie's break goes to `ELF_ET_DYN_BASE`, any other's one page up; then `arch_randomize_brk` adds up to 1 GiB (`randomize_page(mm->brk, SZ_1G)`) [read].
- **Where an `ET_DYN` goes:** with `PT_INTERP` at `ELF_ET_DYN_BASE` (`DEFAULT_MAP_WINDOW / 3 * 2`, about `0x5555_5555_4000`) plus `arch_mmap_rnd()`. Without one (static-pie, or `ld.so` run directly) at bias 0 and no `MAP_FIXED`, so the top-down allocator puts it at the random mmap base below the stack, "so a program the loader later loads cannot collide with it" [read]. A `p_align` over 4096 is honoured by a trial map [read].
- **`AT_PHDR`** comes from the `PT_LOAD` whose file range holds `e_phoff` (`e_phoff - p_offset + p_vaddr + load_bias`), not from `PT_PHDR` [read].

## Linux: the initial stack

- **Strings first** (`fs/exec.c`): the top 8 bytes stay zero; then the file name (its address `AT_EXECFN`), the environment's strings, the arguments' strings, each set copied last first, so they lie upward in order. No arguments: an empty `argv[0]` is added, `argc` 1 [read].
- **Then** (`create_elf_tables`): `arch_align_stack` (minus up to 8 KiB at random, then 16-aligned); the platform string `"x86_64"`; 16 random bytes (`AT_RANDOM`); then room for the pointers, rounded so **the final `rsp` is 16-aligned and points at `argc`** (`STACK_ROUND`) [read].
- **From `rsp` up:** `argc`, `argv[]`, NULL, `envp[]`, NULL, the auxiliary vector's pairs ending in `AT_NULL`, padding, the random bytes, the platform string, the strings [read].
- **The auxiliary vector**, in this order on x86-64 [read]:

| Entry | Number | Value |
|---|---|---|
| `AT_SYSINFO_EHDR` | 33 | the vDSO's base, only with a vDSO |
| `AT_MINSIGSTKSZ` | 51 | `get_sigframe_size()` |
| `AT_HWCAP` | 16 | CPUID leaf 1's EDX |
| `AT_PAGESZ` | 6 | 4096 |
| `AT_CLKTCK` | 17 | 100 [unverified] |
| `AT_PHDR`, `AT_PHENT`, `AT_PHNUM` | 3, 4, 5 | the headers' address, 56, `e_phnum` |
| `AT_BASE` | 7 | the loader's base; 0 when static |
| `AT_FLAGS` | 8 | 0 |
| `AT_ENTRY` | 9 | the entry plus the bias |
| `AT_UID`, `AT_EUID`, `AT_GID`, `AT_EGID` | 11 to 14 | the ids |
| `AT_SECURE` | 23 | set-user-id or alike |
| `AT_RANDOM` | 25 | the 16 bytes' address |
| `AT_HWCAP2` | 26 | `elf_hwcap2` |
| `AT_EXECFN` | 31 | the file name's address |
| `AT_PLATFORM` | 15 | the platform string's address |
| `AT_EXECFD` | 2 | only for `binfmt_misc` |
| `AT_RSEQ_FEATURE_SIZE`, `AT_RSEQ_ALIGN` | 27, 28 | with `CONFIG_RSEQ` |
| `AT_NULL` | 0 | the end |

- **Registers** (`start_thread_common`, `ELF_PLAT_INIT`): `rip` the entry, `rsp` the stack, `cs` and `ss` the user selectors, `ds`, `es`, `fs`, `gs` 0, FS and GS bases 0; `rflags` `0x202` (IF and the fixed bit); `rbx`, `rcx`, `rdx`, `rsi`, `rdi`, `rbp`, `r8` to `r15` zero; `rax` is `execve`'s return, 0 [read; `rax` unverified]. The FPU's initial state: `FCW` `0x37f`, `MXCSR` `0x1f80` [read].

## Linux: limits and randomization

- **Arguments:** a string at most `MAX_ARG_STRLEN` (32 pages, 128 KiB), at most `MAX_ARG_STRINGS` (`0x7FFFFFFF`), else `-E2BIG`. All of them within `min(_STK_LIM / 4 * 3, rlimit / 4)`, at least `ARG_MAX` (128 KiB), less the pointers' room (`(max(argc, 1) + envc) * 8`): `-E2BIG` past it [read].
- **The stack:** the default limit `_STK_LIM` 8 MiB; grown at once by `min(rlimit, size + 128 KiB)`; a guard gap of 256 pages (1 MiB) [read]. Its top `STACK_TOP` is `(1 << 47) - 4096`, moved down by up to `STACK_RND_MASK` (`0x3fffff`) pages, 16 GiB [read].
- **The mmap base:** `PAGE_ALIGN(task_size - gap - rnd)`, the gap being the stack limit, the stack's randomization and the guard gap, clamped to 128 MiB up to 5/6 of the space; 28 random page bits [read].
- **Off** with the personality's `ADDR_NO_RANDOMIZE` or `randomize_va_space` 0 [read].

## Other kernels

- **FreeBSD** (`sys/kern/imgact_elf.c`) [read]: in the kernel. It checks what Linux does not: class, data, version; the header table's end not wrapping; at most 128 headers; `p_align` a power of two, at most the largest superpage; the total of `p_memsz` not overflowing; `p_offset + p_filesz` inside the file; one `PT_INTERP`. Every mapping is `MAP_CHECK_EXCL`, so overlapping segments fail with `EINVAL`. Whole file pages are mapped copy-on-write from the file's pages; only partial pages are copied. Its Linux emulation (`linux_elf.c`) builds Linux's stack straight into user memory.
- **Managarm** (`posix/subsystem/src/exec.cpp`) [read]: in its user-space POSIX server. Checks the magic, type, `e_phentsize`, the table at most 64 KiB, offset and address agreeing within a page, `p_filesz <= p_memsz`, no overflow; it **refuses write with execute** (`ENOEXEC`). The stack is built in a buffer, 16-alignment asserted, written in one go; no `AT_RANDOM`; no ASLR.
- **Asterinas** (`kernel/src/process/program_loader/`) [read]: in the kernel. The headers parsed apart from the mapping (`ElfHeaders`, `LoadablePhdr`), every sum checked (`checked_add`), each refusal with Linux's error. It also requires the entry and `AT_PHDR` inside a loaded segment and reserves the whole span first. Segments mapped lazily from the page cache. The stack by a separate builder (`InitStackWriter`), a bump allocator failing with `E2BIG`, its argument ranges kept for `/proc`. Its tests write hand-made ELF files and check each `execve` error.
- **Haiku** (`src/system/kernel/elf.cpp`) [read]: the kernel loads only its runtime loader, trusted, with weak checks; programs are loaded in user space. Its own stack layout, not Linux's.

## The plan

Linux's behaviour to the letter where programs see it; Asterinas's split of a pure check from the mapping; the stack built in a buffer as Managarm. Three stages (`ROADMAP.md`).

- **1. The check** (`lib/elf.c`, pure, tested on Windows on made-up files):
  - `elfCheckHeader` reads the 64-byte header: the magic, type, machine and `e_phentsize` as Linux, `-ENOEXEC`. Class and data are checked too (Linux's binary handler is built for 64-bit, little-endian files only).
  - `elfCheckSegments` reads the header table into a plan: each `PT_LOAD`'s address, offset, sizes and rights; the entry; `AT_PHDR`'s address, from the segment holding `e_phoff`; whether the stack runs; the largest power-of-two alignment. Linux's `-EINVAL`s as Linux. Its cost grows with the headers, at most 73.
  - **Stricter than Linux, each a comment saying why:** a segment's file range inside the file (`-ENOEXEC`), since its bytes are copied, not mapped; segments sorted and on no page in common (`-EINVAL`), as the ELF spec asks and FreeBSD enforces, where Linux overwrites; an alignment at most 1 GiB (`-EINVAL`), FreeBSD's; at least one `PT_LOAD` for `ET_EXEC` too.
  - **`PT_INTERP` refused** (`-ENOEXEC`) until dynamic programs come (their own roadmap line).
  - Write-and-execute allowed, as Linux. `PT_GNU_PROPERTY` ignored until shadow stacks.
- **2. The stack:** a pure builder in a kernel buffer, Linux's layout and order above, the random bytes and offsets given by the caller, so tests fix them; `-E2BIG` at Linux's limits.
- **3. Loading:** a new address space; each segment's pages zeroed, its file bytes copied in, its rights set; the stack copied; Linux's registers; Linux's random stack top, mmap base, break and static-pie base. Copying costs the program's size; mapping from the page cache replaces it once files exist (its own roadmap line). A boot test runs a static program built by Clang for Linux, handed over by Limine as a module, checking its stack and ending with an exit code.
