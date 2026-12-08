# The vDSO

Covers: `src/vdso/`, `src/lib/clock_types.h`, `src/time/clock_page.h`, `src/proc/kernel_vdso.c`, `src/proc/kernel_vdso.h`, `src/proc/vdso_image.S`

What programs ask for most, answered without entering the kernel: a small library placed in each of them, and the page it reads. Why, and what Linux does: `docs/research/VDSO.md`; the calls behind it: `clock-calls.md`. `vdso=0` on the command line leaves it out, as Linux's.

## The two mappings

| Mapping | What it is | Rights |
|---|---|---|
| `[vvar]` | `kernelClockPage`: the kernel's own clock (`time.md`), the date's offset, whether the clock is the TSC, the random generator's generation | Read, for good |
| `[vdso]`, right above it | The library, two pages | Read and run; may be made writable |

- **One clock, one piece of code:** the page is the clock the kernel reads itself, and both read it by the same inline `clockRead`.
- **Written only when the rate or the date changes,** and at a random reseed, once a minute; Linux rewrites its page each tick. Idle cores stay asleep.
- **Nothing else lies on the clock's page,** as every program can read it. The generation tells only how often the kernel reseeded.
- **The same physical pages in every program,** part of the kernel's image: `address-spaces.md`, "Special mappings".
- **Placed by the loader** (`mapVdso` in `proc/exec.c`) where `mmap` would put it, once the program is mapped, as Linux's `map_vdso`. Programs find it by `AT_SYSINFO_EHDR`, first in the auxiliary vector.
- **Mapped at once,** where Linux waits for the first touch: every libc reads it as it starts, and a fault costs more than an entry.

## The library

- **Six functions,** version `LINUX_2.6`, each also under its plain name: `__vdso_clock_gettime`, `__vdso_clock_getres`, `__vdso_gettimeofday`, `__vdso_time`, `__vdso_getcpu`, `__vdso_getrandom`.
- **What programs run fits the first page,** so one TLB entry (no loops unrolled for it); the second holds the section headers, for debuggers.
- **The system call instead** for CPU-time clocks, unknown ones, and every clock when the kernel's is the HPET or the PM timer, which a program cannot read. The resolution needs no clock.
- **A bad pointer** is the program's `SIGSEGV`, not `-EFAULT`, as with Linux's.
- **Built apart** from the kernel (the Makefile's `VDSO`): for Linux's user mode, no jump tables, unwind tables for debuggers, then put whole into the kernel's read-only data.
- **Nothing relocates it,** so the linker script (`src/vdso/vdso.ld`) stops the build on a relocation or on data of its own. It finds the clock's page a page below itself.
- **Both hash tables,** as Linux's: older libcs read only the old kind.

**Not in it yet:** Linux's note with its version, `[vvar_vclock]` (hypervisors' clocks).

**Cost:** a program started takes two region records and three page-table entries. A read of the clock is an `lfence`, the TSC, one cache line or two, and two or three multiplies.

## The core's number

- **Two places hold it on each core:** the limit of the GDT's last segment, read by LSL, and `TSC_AUX`, read by RDPID on newer CPUs (and by RDTSCP).
- **LSL is built in, RDPID written over it at boot** where the CPU has it, so no call tests a flag. The place is the image's entry point, a field a library does not use.
- **The whole value is the number,** as the node is 0. Linux keeps the node above bit 12, so its answer is wrong past 4096 cores.
- **`test-ibrs` and `test-wishes`** use `TSC_AUX` for something else (`speculation.md`): those boots stay on LSL.
- **Checked at each boot:** every core's two places against its number, with no log line.

## Random bytes

Linux's `getrandom` in the vDSO, its checks in their order, the same 144 bytes of state.

- **A ChaCha20 generator in the program,** keyed by the system call. A refill is two blocks: 96 bytes to hand out and the next key. Larger requests get whole pairs of blocks straight into their buffer.
- **A new key when the kernel reseeds:** each draw compares the state's generation with the page's, before and after. If it moved meanwhile, the bytes are thrown away and drawn again; after two tries the system call answers.
- **The state is `MAP_DROPPABLE` memory** the libc maps, one a thread: zeroed in a fork's child and whenever the kernel wants the page, never in a core dump. A zeroed state has generation 0, so it is never drawn from.
- **Nothing left behind:** a refill overwrites its key, and bytes are zeroed as they are handed out.
- **In assembly** (`vdso/chacha20.S`), as a compiler may put parts of the key on the stack. SSE2, two blocks at once, its registers cleared after. AVX2 is not used: most requests are a few bytes.
- **A signal handler** drawing from the state it interrupted gets the system call.

## Tests

- **`tests/special_mapping_test.c`, `tests/exec_test.c`:** the mappings' rules, where the loader puts them.
- **`tests/vdso_chacha20_test.c`:** the assembly against the kernel's C, its 64-bit counter, the key overwritten, the registers cleared.
- **`tests/programs/vdso_check.c`,** run twice in `boot-elf-test`: finds the library as musl does, each clock between two system calls' answers, whether a system call was made (`syscall` leaves its address in RCX), the core's number, random bytes (RFC 8439's stream from a known key, a new key when due, a state lost during a draw), the rights, the copy, the move, then `SIGSEGV` on the clock's page. The second run finds the library clean.
- **`boot-elf-norandmaps-test`** runs it on the HPET, where the time must come by system call, and with RDPID.
- **`tests/programs/call_cost.c`** times the clock, 4 random bytes and the core's number both ways, for real machines.
