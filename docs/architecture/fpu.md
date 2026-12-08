# The vector registers

Covers: `src/arch/fpu.c`, `src/arch/fpu.h`

User threads' x87, SSE, AVX and AVX-512 registers, kept as Linux keeps them. Why each choice: `docs/research/USER_MODE.md`. The switch that saves them: `sched.md`; the return to user mode that loads them: `syscalls.md`.

## The choice

`fpuStartBoot`, on the boot core beside its `syscall` MSRs, reads CPUID and chooses once (`fpuKernel`, read-only after init), as Linux's `fpu__init_system_xstate`. Tests: `tests/fpu_test.c`.

- **The method,** Linux's order: XSAVES, XSAVEC, XSAVEOPT, XSAVE; FXSAVE where the CPU has no XSAVE. XSAVEC and XSAVES write the compacted format, the others the standard one.
- **The states,** XCR0: those the CPU has among x87, SSE, AVX and AVX-512's three (`FPU_USER_FEATURES`, 0xe7). MPX's never, as Linux dropped MPX; PKRU waits for protection keys' calls, AMX for a CPU with it and its `arch_prctl` permission (both on the roadmap). FXSAVE takes x87 and SSE.
- **Without AVX** (`fpuStartBoot(false)`, called again once the defences are chosen): x87 and SSE alone, GDS's defence where its microcode is missing (`speculation.md`).
- **The size,** Linux's `xstate_calculate_size` from CPUID leaf 0xD: compacted, the legacy area and header (576 bytes) then each state packed, padded to 64 where CPUID marks it; standard, the furthest state's end. 832 bytes for AVX, 2432 compacted or 2688 standard with AVX-512, 512 for FXSAVE.
- **Each core** (`fpuStartCore`, Linux's `fpu__init_cpu`): CR0's TS and EM cleared, MP, NE and AM set (Linux's `CR0_STATE`); CR4's OSFXSR and OSXMMEXCPT, OSXSAVE and XCR0 where XSAVE is used, IA32_XSS 0 with XSAVES (no supervisor states); `fninit`.
- **The boot line** is Linux's: `x86/fpu: Enabled xstate features 0x7, context size is 832 bytes, using 'standard' format.`, or `x86/fpu: x87 FPU will use FXSAVE`.

## A thread's registers

- **Its area** (`struct FpuState`): `kmalloc`ed with the thread by `userThreadCreateOn`, 64-byte aligned as XSAVE wants (kmalloc aligns a power of two to itself; checked), freed with the thread. A kernel thread has none.
- **The first state** (`fpuInitArea`), Linux's `init_fpstate`: FCW 0x37f, MXCSR 0x1f80, the rest zero; XSAVE's header marks x87 and SSE to be read (so MXCSR is) and, compacted, its format (bit 63 and the states).
- **Saved at a switch** away from a user thread (`sched.md`), Linux's `switch_fpu`, then marked to load (`needLoad`, Linux's `TIF_NEED_FPU_LOAD`) and its core noted (`lastCore`, Linux's `last_cpu`). Not again while still marked: it never got back to user mode, so its area holds them; not for a dying thread (Linux's `fpu__drop`).
- **Loaded on the way back to user mode,** last, interrupts off (`syscalls.md`), Linux's `fpregs_restore_userregs`: skipped when this core still holds them, its last area loaded (`fpuOwner`, Linux's `fpu_fpregs_owner_ctx`) being this one and the thread's last core this one (`fpuMustLoad`). A new thread names no core, so an area's address handed out again never matches a stale owner.
- **The kernel never uses them:** it is built without SSE, so nothing saves around the kernel's own code, and a switch between kernel threads, or to one and back, costs nothing.

**Cost:** one save as a user thread leaves a core; one load on its return unless the core still holds them, so a thread switching with kernel threads only, or yielding to none, loads nothing. Nothing at all without user threads.

## At boot

`boot-user-test` (QEMU's default CPU, FXSAVE) and `boot-user-max-test` (`--cpu max`: XSAVEOPT, standard, AVX) run `test-user`'s vector checks: a new thread sees FCW 0x37f and MXCSR 0x1f80, before and after other threads ran on its core; two threads of one space on one core take 1000 turns each, passed by a shared word (a plain yield may pick the yielder again), each keeping its own 16 XMM registers, its YMM upper halves where there is AVX, and its MXCSR. QEMU's software CPU has neither XSAVEC nor XSAVES: the compacted format, which both target machines use, runs only on real hardware.
