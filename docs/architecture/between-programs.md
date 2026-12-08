# Defences between programs

Covers: `src/speculation/wishes.c`, `src/speculation/wishes.h`, `src/sched/kernel_wishes.c`, `src/sched/kernel_wishes.h`, `src/syscall/prctl.c`, `tests/wishes_test.c`

The other defences keep programs out of the kernel's data (`speculation.md`). These keep one program out of another's, such as a browser tab out of a password manager. They cost speed, so as in Linux a thread gets them by asking; a game that doesn't ask pays a few compares a thread switch.

| Danger | Defence | By default |
|---|---|---|
| A program trains a core's branch guesses, and the next program on that core follows them | IBPB: the core forgets every guess | Where a thread asked |
| The same, at the same time, from a core's other hardware thread | STIBP, a bit: the two threads' guesses kept apart | Where a thread asked; always on where the CPU prefers it, as a Zen 4 |
| Speculative store bypass: a load runs ahead of an earlier store and for a moment sees the old value, which code run inside a program (a browser's scripts) can use against it | SSBD, a bit: no load does | Where a thread asked |

## Asking: `prctl`

`prctl(PR_SET_SPECULATION_CTRL, which, control, 0, 0)` and `PR_GET_SPECULATION_CTRL`, Linux's `arch_prctl_spec_ctrl_set` and `arch_prctl_spec_ctrl_get`, are the only `prctl` options so far; others are `-EINVAL`.

- **`which`:** store bypass (0) or indirect branches (1). The L1D flush (2) is refused with `-EPERM`, as Linux does without its `l1d_flush=on`.
- **`control`:** enable, disable, or disable for good (`PR_SPEC_FORCE_DISABLE`); for store bypass also until `execve` (`PR_SPEC_DISABLE_NOEXEC`). What is enabled or disabled is the guessing, not the defence.
- **The wish is the thread's** (`struct SpeculationWishes`), and holds at once: its registers change, and for branches the guesses made until then are dropped.
- **Where the boot decided for everyone** (`spectre_v2_user=`, `spec_store_bypass_disable=`), Linux's answers: `-ENXIO`, `-EPERM`, or 0 with nothing to do.

## At a thread switch

- **The two bits** are in `IA32_SPEC_CTRL`. They are looked at only when the leaving and the next thread wish differently, and written only when the value changes. With IBRS at entry just the core's copy changes, as the way to user mode writes the register anyway. A kernel thread wishes nothing, so an idle core does not slow its neighbour; with IBRS at entry the bits stay until the next entry or exit writes them, as in Linux.
- **IBPB** is sent before a user thread runs if another program's guesses may be on the core and one of the two asked (`guessesMustDrop`). Going to a kernel thread and back sends none. With `spectre_v2_user=on` it is sent at every change of program. A CPU without IBPB is never sent one.
- **SBPB** takes its place, a command that leaves the returns' guesses, on CPUs that have it and need no SRSO defence, as Linux's `x86_pred_cmd`. The return predictor is then filled either way.

**Stricter than Linux:** Linux looks only when the address space changes, but the wish is a thread's. If program C runs, then a thread of P that did not ask, then one of P that did, Linux sends nothing at the last switch, and the thread that asked runs on C's training (read in `switch_mm_irqs_off`, not tried as an attack). So each core also remembers whether another program's guesses may be left (`foreign`) and whether a thread that asked has run since the program came (`guarded`). Spaces are told apart by ID, never reused, where Linux compares pointers.

## Older AMD CPUs

Before `IA32_SPEC_CTRL` had the store bypass bit, it was a bit of `LS_CFG` (54 in family 15h, 33 in 16h, 10 in 17h); a hypervisor may offer `VIRT_SPEC_CTRL` instead. In family 17h a core's two threads share that bit, so it is off while either wants it: a lock and a count a core (`struct SharedStoreBypass`), Linux's `amd_set_core_ssb_state`. If `LS_CFG` cannot be read, store bypass stays on and the log says so.

## Not yet

On `ROADMAP.md`: wishes inherited by `clone` and `fork`, the one that ends at `execve`, seccomp asking by itself, and the L1D flush.

## Tests

- **`tests/wishes_test.c`:** every answer of `prctl`, when guesses are dropped (the three-thread case above among them), the bits a wish sets, Zen 1's shared switch, and real switches on a fake core.
- **`tests/speculation_test.c`:** which register each CPU uses, and which command.
- **`boot-patch-all-test`, `boot-ibrs-test`** (`test-wishes`): two programs take 1000 turns each on one core, then two threads of one program. QEMU drops writes to the real register, so `TSC_AUX` stands in, which a program reads by `rdtscp`: a thread that asked sees its bits at every turn, one that did not never does. Guesses were dropped 0 times where neither asked, once a switch (about 2000 times) where one did, and 2 or 3 times within one program. The first test writes the register at the switch, the second on the way to user mode.
- **`boot-untrain-test`**, a Zen 2 without the newer bit, sets up the shared `LS_CFG` switch.
- **Untested on real hardware:** that an attack is stopped, what an IBPB costs, and `LS_CFG`.
