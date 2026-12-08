# The vDSO

Covers: `src/vdso/`, `src/lib/clock_types.h`, `src/time/clock_page.h`, `src/proc/kernel_vdso.c`, `src/proc/kernel_vdso.h`, `src/proc/vdso_image.S`

The time without a system call: a small library the kernel places in every program, and the page it reads. Why, and what Linux does: `docs/research/VDSO.md`; the calls behind it: `clock-calls.md`. `vdso=0` on the command line leaves it out, as Linux's.

## The two mappings

| Mapping | What it is | Rights |
|---|---|---|
| `[vvar]` | `kernelClockPage`: the kernel's own clock (`time.md`), the date's offset, whether the clock is the TSC | Read, for good |
| `[vdso]`, right above it | The library, one page | Read and run; may be made writable |

- **One clock, one piece of code:** the page is the clock the kernel reads itself, and both read it by the same inline `clockRead`.
- **Written only when the rate or the date changes,** where Linux rewrites its page each tick: idle cores stay asleep.
- **Nothing else lies on the clock's page,** as every program can read it.
- **The same physical pages in every program,** part of the kernel's image: `address-spaces.md`, "Special mappings".
- **Placed by the loader** (`mapVdso` in `proc/exec.c`) where `mmap` would put it, once the program is mapped, as Linux's `map_vdso`. Programs find it by `AT_SYSINFO_EHDR`, first in the auxiliary vector.
- **Mapped at once,** where Linux waits for the first touch: every libc reads it as it starts, and a fault costs more than an entry.

## The library

- **Four functions,** version `LINUX_2.6`, each also under its plain name: `__vdso_clock_gettime`, `__vdso_clock_getres`, `__vdso_gettimeofday`, `__vdso_time`.
- **The system call instead** for CPU-time clocks, unknown ones, and every clock when the kernel's is the HPET or the PM timer, which a program cannot read. The resolution needs no clock.
- **A bad pointer** is the program's `SIGSEGV`, not `-EFAULT`, as with Linux's.
- **Built apart** from the kernel (the Makefile's `VDSO`): for Linux's user mode, no jump tables, unwind tables for debuggers, then put whole into the kernel's read-only data.
- **Nothing relocates it,** so the linker script (`src/vdso/vdso.ld`) stops the build on a relocation or on data of its own. It finds the clock's page a page below itself.
- **Both hash tables,** as Linux's: older libcs read only the old kind.

**Not in it yet:** `getcpu` and `getrandom`, Linux's note with its version, `[vvar_vclock]` (hypervisors' clocks).

**Cost:** a program started takes two region records and two page-table entries. A read is an `lfence`, the TSC, one cache line or two, and two or three multiplies.

## Tests

- **`tests/special_mapping_test.c`, `tests/exec_test.c`:** the mappings' rules, where the loader puts them.
- **`tests/programs/vdso_check.c`,** run twice in `boot-elf-test`: finds the library as musl does, each clock between two system calls' answers, whether a system call was made (`syscall` leaves its address in RCX), the rights, the copy, the move, then `SIGSEGV` on the clock's page. The second run finds the library clean.
- **`boot-elf-norandmaps-test`** runs it on the HPET, where the time must come by system call.
- **`tests/programs/call_cost.c`** times the clock both ways, for real machines.
