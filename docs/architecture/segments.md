# Segment registers and `arch_prctl`

Covers: `src/arch/segments.c`, `src/arch/segments.h`, `src/syscall/arch_prctl.c`, `src/syscall/arch_prctl.h`

Where a program's FS and GS point. A libc keeps each thread's own data (`errno`, `thread_local` variables) at FS's base; Wine keeps Windows' per-thread block at GS's. Followed: Linux v6.12's `do_arch_prctl_64` and `__switch_to`. Tests: `tests/arch_prctl_test.c`, `tests/fpu_switch_test.c`; in QEMU, the four boot tests below.

## The call

`arch_prctl(option, argument)`, Linux's `do_arch_prctl_64`:

- **`ARCH_SET_FS`, `ARCH_SET_GS`:** the base set and its selector made 0; an address at or past `USER_SPACE_END` is `-EPERM`.
- **`ARCH_GET_FS`, `ARCH_GET_GS`:** the base written to the address given, `-EFAULT` where it cannot be (`copyToUser`, `user-access.md`).
- **Any other option** is `-EINVAL`; those still to come are on `ROADMAP.md`.

The bases are reached through two functions (`struct UserBaseAccess`), so the unit tests give it fakes.

## FSGSBASE

`rdfsbase`, `wrfsbase` and GS's pair let a program move its bases without a call.

- **Turned on** by `execStart` where the CPU has it (CR4 bit 16), before the other cores wake: the trampoline gives each the boot core's CR4. Programs are told by `AT_HWCAP2`'s bit 1 (`HWCAP2_FSGSBASE`). `nofsgsbase` on the command line leaves it off, with Linux's line.
- **GS can then hold any canonical address,** a kernel one too, so no entry may judge by its value whose GS is loaded. Ours never did: they go by the saved CS, or save GS's base and set the core's (`interrupts.md`, `nmi.md`).
- **Without it** (Intel before 2012, QEMU's default CPU) the kernel uses the MSRs. Linux skips the read there and trusts the base last set by `arch_prctl`; ours is slower, but always what the CPU holds.

## A thread's registers

`struct UserSegments`, all zero for a new thread: the selectors in DS, ES, FS and GS, and the two bases.

- **At a switch** (`switchSegments` in `sched/thread.c`), interrupts off: a user thread leaving is saved unless dying, a user thread arriving is loaded. Linux does both at every switch; the kernel uses none of these registers, so here a kernel thread leaves the last user thread's in place.
- **Selectors first,** as loading one changes its base, and only when the core's or the thread's is not 0. The core's are read, as a kernel thread may have run between.
- **The user's GS** waits in `IA32_KERNEL_GS_BASE` while the kernel runs. It is reached between two `swapgs` in one piece of assembly, as Linux's `__wrgsbase_inactive`; an NMI there sets GS itself.

**Cost:** a switch between two user threads is eight selector reads, two base reads and two base writes; to a kernel thread, the save alone; between kernel threads, two compares. Nothing when idle.

## At boot

- **`boot-user-test`** (no FSGSBASE) and **`boot-user-max-test`** (with it): two threads on one core keep different selectors and bases over 1000 turns each. With FSGSBASE, one has a kernel address in GS, and so does the spinner an NMI and the slice's timer interrupt.
- **`boot-elf-test`** (a CPU with FSGSBASE) and **`boot-elf-norandmaps-test`** (the same CPU, `nofsgsbase`): `tests/programs/arch_prctl_check.c` reads its data through FS and GS, checks each refusal and a get into a page never touched, and trades the two bases itself where `AT_HWCAP2` allows.
