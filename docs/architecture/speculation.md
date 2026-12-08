# Speculation defences

Covers: `src/speculation/`, `src/arch/branch_history.S`, `src/arch/cpu_flaws.c`, `src/arch/cpu_flaws.h`, `src/init/speculation.c`, `src/init/speculation.h`, `tests/cpu_flaws_test.c`, `tests/speculation_test.c`

A CPU running ahead on guesses can leak the kernel's data to a program. Which flaws a CPU has differs from model to model, so at boot the kernel works out this CPU's and chooses a defence for each, as Linux does. What the flaws are, and the stages: `docs/research/SPECULATION.md`.

**Turned on:** page-table isolation (`pti.md`), the LFENCEs at `swapgs`, patched into the code where chosen (`code-patching.md`), the LFENCE before user copies, on every CPU, and the buffers' and branches' defences below, retpolines and ITS's among them (`retpolines.md`), and the returns' on Zen 1 to 4 (`safe-return.md`). Those between programs, mostly for threads that ask, are in `between-programs.md`.

## From CPU to defence

| Step | Where | Gives |
|---|---|---|
| Read | `speculationReadCpu` in `src/init/` | `struct CpuIdentity`: vendor, family, model, stepping, microcode, `IA32_ARCH_CAPABILITIES`, a bit for each feature |
| Correct | `cpuFeaturesCorrected` | The features, with what Linux knows better than the CPU |
| Judge | `cpuFlaws` | A set of `CPU_FLAW_*`, Linux's `cpu_set_bug_bits` |
| Choose | `speculationChoose` | `struct SpeculationDefences`, Linux's `cpu_select_mitigations` |

All but the first are pure: a made-up CPU in, the answer out, so CPUs nobody here owns are tested too.

- **Two lists of models,** Linux's: one names what a model is free of, everything else taken as flawed (Meltdown, MDS); the other names what a model has, everything else taken as free (Retbleed, SRSO). New flaws found mean new rows: compare with Linux now and then.
- **Corrected:** Zen 3 came before the bit saying it has no Retbleed; TSA's VERW works from a microcode revision for each model; Intel's withdrawn microcode of early 2018 is not trusted. A hypervisor's words stand as they are.
- **SRSO's microcode on Zen 3 and 4 has no CPUID bit.** Linux tries the new command (`PRED_CMD`'s SBPB): taken, the microcode is there; a #GP, sent on by the exception table, means it is not.
- **The choices lean on one another,** so their order is Linux's. On Intel, IBRS at entry is chosen over retpolines because it stops Retbleed too; one VERW clears for MDS, TAA, MMIO Stale Data and RFDS, so turning off one alone does nothing.

**Cost:** once at boot, a few dozen CPUID reads and two short tables. On the CPUs that need them, not yet measured: VERW at each return to user mode and each halt, 32 calls at each thread switch, the history's loop at each system call, IBRS's two register writes on each trip into the kernel. A Zen 4 needs only the first, and safe RET's (`safe-return.md`).

## The buffers

Small buffers inside a core keep data on its way to and from memory, the kernel's too, and a program can sample them (MDS, TAA, MMIO Stale Data, RFDS, TSA). With the right microcode VERW, an old instruction, also empties them.

- **Before user mode,** last before each `sysret` and `iret`, the program's registers already back, so little is touched after it (`CLEAR_BUFFERS` in `arch/asm.h`). Its operand, `verwSelector`, lies in the entries' code: with isolation nothing else of the kernel's code is mapped there.
- **Before a core halts** (`cpuIdleClearsBuffers`), where Linux does: a core's other thread takes over the halted one's share of the buffers, and MMIO Stale Data's reach further.
- **Not covered, as in Linux:** an NMI between VERW and the return may leave a little of what it touched. It is rare, and no program is known to be able to aim it.
- **SRBDS and GDS** (random numbers, vector registers) are stopped by microcode itself, with off switches in `IA32_MCU_OPT_CTRL`. Each core sets them as chosen when it starts and reads them back, warning if they did not take. Firmware may lock GDS's defence on: `Mitigation: Microcode (locked)`, whatever the setting says.
- **`gather_data_sampling=force`** on a CPU without GDS's microcode leaves AVX out of XCR0, so its instructions fault. CPUID still names AVX; programs must ask XGETBV too.

## The branches

A program can train the CPU's guesses of where jumps go, so the kernel for a moment runs code of its choosing (Spectre v2). Built so far, what is set once, what cleans up, and IBRS at entry (the next section):

- **Switches each core sets as it starts** (`chooseBranchSwitches`), read back with a warning if they did not take:
  - Automatic IBRS on AMD (a bit in EFER) and enhanced IBRS on Intel (`IA32_SPEC_CTRL`): the kernel's jumps are not guessed from what programs trained.
  - `BHI_DIS_S`: nor from the history of branches a program took. `RRSBA_DIS_S`, with retpolines: returns guessed from the return predictor alone.
  - STIBP, where it is always on: a core's two threads do not steer each other's jumps. So on an AMD CPU that says it prefers that, with Retbleed's defences on Zen 1 and 2, and with `spectre_v2_user=on`.
  - The register's other defence bits are cleared: the firmware may have left them on.
- **The return predictor filled at a thread switch** (`archSwitchStacks`), with retpolines or IBRS at entry: it remembers where the last calls return to, and after a switch those are another thread's. 32 calls overwrite it, each leading a wrong guess to a trap. CPUs with Automatic or enhanced IBRS jump over it.
- **The branch history cleared at each system call** (`clearBranchHistory`), on Intel's CPUs with BHI but not its bit: Intel's loop of calls and jumps, its inner returns where ITS does not reach. Interrupts do not need it, as in Linux.

## IBRS at entry and exit

Intel's CPUs before enhanced IBRS, Kaby Lake among them, need the IBRS bit of `IA32_SPEC_CTRL` written again at each entry from user mode, and programs run slower with it on. So it is on in the kernel and off in user mode, as Linux's `IBRS_ENTER` and `IBRS_EXIT` (`arch/asm.h`). It stops Retbleed there too.

- **From user mode** (system calls, interrupts, NMIs) it is set before any C code, the kernel's GS and page table loaded. Both ways out clear it just before the program's registers are popped.
- **An NMI, #DB, #DF or #MC from the kernel** may come where it is off, in an entry or exit. The register is kept in r15, the bit set if it was off, and the old value put back after.
- **A jump patched in** (`code-patching.md`) leads to a piece of code outside the entries, which jumps back; other CPUs run a NOP. Linux has the code inline and other CPUs jump over it. Not a call: its return, after the exit's write, could be guessed from what a program trained.
- **The value is a core's own** (`ibrsValue`, Linux's `x86_spec_ctrl_current`), as some of its bits will differ from program to program.
- **An idle core keeps it on** in `hlt`, as in Linux, which clears it only in deeper sleep.

## Settings

Linux's names and words: `mitigations=`, `spectre_v2=`, `spectre_v2_user=`, `retbleed=`, `spec_rstack_overflow=`, `spec_store_bypass_disable=`, `mds=`, `tsx_async_abort=`, `mmio_stale_data=`, `reg_file_data_sampling=`, `srbds=`, `gather_data_sampling=`, `indirect_target_selection=`, `spectre_bhi=`, `tsa=`, and `nospectre_v1`, `nospectre_v2`, `nospec_store_bypass_disable`.

- **`mitigations=off`** chooses no defence and, unless `pti=on`, turns page-table isolation off.
- **A flaw's own setting wins** over `mitigations=`.
- **`nosmt`** in any of them is kept as a wish (`smtOff`); nothing turns a core's second thread off yet.

**Where we differ from Linux:**

- Flaws and words only a virtual machine's guests give meaning are left out (`vm`, `vmexit`, `ibpb-vmexit`), as are call depth tracking (`stuff`) and `l1tf=`. Entries not present are always inverted, which is all L1TF needs without guests.
- A value with an unknown word is refused whole, so a typo never turns off half the defences.
- Zhaoxin's CPUs are defended as unknown ones; Linux frees them of some flaws.

## The log

`speculationReport` logs Linux's line for each flaw the CPU has, the words its `/sys/devices/system/cpu/vulnerabilities/` shows. It comes after the cores are woken, not with the choice: `boot-screen-large-test`'s 45 rows have no room for more early lines.

## Tests

- **`tests/cpu_flaws_test.c`:** Kaby Lake's and Zen 4's whole sets, the Atoms, steppings, each bit that frees a CPU, hypervisors, the microcode revisions.
- **`tests/switch_test.c`** runs the fill, as the Windows tests are never patched.
- **`tests/speculation_test.c`:** the branches' switches for each CPU and setting; what Kaby Lake (new and old microcode), Alder Lake, Zen 4 and Zen 2 get, each setting, the defences that share, microcode's switches, `mitigations=off` leaving none.
- **`boot-patch-all-test`, `boot-user-pti-test`:** user programs with VERW at every way out and the history's loop at every call, without and with isolation; `spectre_v2=retpoline,lfence` is what makes QEMU's CPU want the loop. **`boot-mitigations-off-test`:** threads and a program with the fill skipped. **`boot-no-avx-test`:** AVX off. QEMU has no buffers and no branch predictor, and its CPU names none of the switches, so clearing and switching wait for a real CPU.
- **`boot-ibrs-test`, `boot-ibrs-pti-test`:** IBRS at entry without and with isolation. QEMU drops writes to the real register, so `test-ibrs` uses `TSC_AUX` in its place, which QEMU stores and a program reads by `rdtscp`: on in system calls, interrupts and NMIs, off in user mode, also after an NMI inside the entry or exit. In such a boot it does not hold the core's number (`vdso.md`). That is why the register's number is a word (`ibrsRegister`, read-only after init). Retpolines turn plain with it, as with real IBRS; the second test also forces ITS's defence. #DB's and #MC's place is only counted.
- **`boot-speculation-test`:** a Zen 4 not saying it is QEMU's, so the probe runs: safe RET chosen, TSA without its microcode. QEMU takes any command, so the #GP path was seen once by hand, pointed at a register that faults.
