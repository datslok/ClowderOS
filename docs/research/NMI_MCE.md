# NMI and machine checks

How the kernel survives the two interrupts it cannot mask: the NMI (vector 2), which hardware, a watchdog or another core sends, and the machine check (#MC, vector 18), the CPU reporting its own hardware error. Today both panic. From Linux, FreeBSD, OpenBSD, Managarm, Asterinas, Haiku, Windows' documentation, the Intel SDM, AMD's APM and QEMU. Written Dec 2, 2026, before the code. The exception entry and the IST stacks: `INTERRUPTS.md`.

Tags: **[read]** is stated in a source, **[inf]** is our inference, **[unverified]** was recalled, second-hand or from a search snippet.

## Sources

- Linux (torvalds/linux master, Dec 2026): `arch/x86/entry/entry_64.S` (`asm_exc_nmi`), `entry_fred.c`; `arch/x86/kernel/nmi.c`, `reboot.c`, `smp.c`, `apic/hw_nmi.c`, `apic/ipi.c`, `idt.c`; `arch/x86/kernel/cpu/mce/core.c`, `severity.c`, `amd.c`, `intel.c`, `genpool.c`, `dev-mcelog.c`, `internal.h`; `arch/x86/include/asm/mce.h`, `msr-index.h`, `mach_traps.h`, `nmi.h`, `page_64_types.h`; `arch/x86/mm/extable.c`; `lib/nmi_backtrace.c`; `kernel/watchdog.c`, `watchdog_perf.c`; `kernel/printk/printk.c`, `printk_safe.c`; `Documentation/admin-guide/sysctl/kernel.rst`. LWN, "The x86 NMI iret problem" (Rostedt, Mar 2012).
- FreeBSD (main): `sys/amd64/amd64/exception.S`, `trap.c`; `sys/x86/x86/cpu_machdep.c`, `mp_x86.c`, `mca.c`; `sys/x86/isa/nmi.c`; `sys/x86/include/specialreg.h`.
- OpenBSD (master): `sys/arch/amd64/amd64/vector.S`, `trap.c`, `machdep.c`, `intr.c`. Managarm (master): `kernel/thor/arch/x86/ints.cpp`, `stubs.S`, `cpu.cpp`, `pic.cpp`. Asterinas (main): `ostd/src/arch/x86/trap/idt.rs`, `gdt.rs`, `mod.rs`. Haiku (master): `src/system/kernel/arch/x86/64/descriptors.cpp`.
- Intel SDM vol. 3 (325384-093, Sept 2026): 7.7 (NMI), 7.14.5 (IST), chapter 8 (FRED), chapter 13 (ICR, tables 13-3 and 13-4), chapter 18 (machine-check architecture; 15 in older editions). AMD APM vol. 2 rev. 3.38: 8.1.4, 8.2.3, 8.9.4, chapter 9. AMD's PPRs and SMCA bank lists were not read.
- QEMU (master): `hw/i386/x86.c`, `hw/intc/apic.c`, `target/i386/cpu.c`, `helper.c`, `monitor.c`, `tcg/system/seg_helper.c`, `misc_helper.c`; `hmp-commands.hx`. Microsoft Learn: `KeRegisterNmiCallback`.

## The NMI

### What the hardware does [read]

- **Blocked until the next IRET:** after an NMI, the CPU holds back further NMIs until an IRET runs, any IRET, including one ending a #PF, #DB or #BP taken inside the NMI handler (SDM 7.7.2). Intel unblocks once IRET starts, even if it then faults; AMD only once it completes (APM 8.1.4).
- **One kept:** NMIs arriving while blocked are merged; one is latched and delivered after the IRET (SDM 7.7.3; Linux: "the latch is binary").
- **IST:** the gate's IST loads RSP from the TSS every time (SDM 7.14.5). So a second NMI let in early by a nested IRET writes its frame over the first one's, at the same top of the same stack (Linux's comment: "the nested NMI will corrupt the stack of the previous NMI").
- **Self-NMI:** the ICR's Self and All-Including-Self shorthands are invalid with NMI delivery (SDM tables 13-3, 13-4); no shorthand with the core's own APIC ID is valid, and All-Excluding-Self is. x2APIC's SELF IPI MSR (0x83f) sends only fixed vectors.
- **FRED** (CPUID 7.1 EAX bit 17, CR4 bit 32): an NMI's frame carries a bit (18 of the saved SS) and only ERETS/ERETU with that bit unblocks, so a nested #PF's return no longer does; stack levels put a nested event below the current frame instead of over it (SDM chapter 8). First in Intel's Panther Lake; Linux 7.1 turns it on by default; AMD says Zen 6 [unverified, press].
  - **Linux's setup** (`fred.c`, `fred.h`) [read]: `FRED_CONFIG` holds the entry point (ring-3 events at it, ring-0 at +256, Xen's notes), a 64-byte red zone, interrupts at level 0; `STKLVLS` two bits a vector: #DB 1, NMI 2, #MC 2, #DF 3; RSP1-3 the old IST stacks of #DB, NMI, #DF. Then CR4.FRED and the IDT invalidated. Frames 64-byte aligned; the event data word holds CR2 or DR6. `swapgs` and `sysret` fault under FRED, so its user half goes with the `syscall` entry (phase 4).
  - **Where it runs** (Dec 3, 2026) [read]: QEMU 11.1's TCG refuses it (`TCG doesn't support requested feature ... fred [bit 17]`), its FRED is for KVM only; Bochs 3.1 emulates it. Neither the test laptop nor the dev PC has it.

### Linux's nested-NMI entry [read, `entry_64.S`]

Linux lets NMI handlers fault (perf reads a user call stack, kprobes, breakpoints), so it must survive the early unblock. On the IST stack, below the CPU's 5-word frame:

| From the stack's top | Holds |
|---|---|
| 5 words | the CPU's frame (SS, RSP, RFLAGS, CS, RIP) |
| 1 | RDX, saved first |
| 1 | "NMI executing", 0 or 1 |
| 5 | the "iret" frame, which a nested NMI may rewrite |
| 5 | the "outermost" frame, copied once, never changed: the C handler's view of the interrupted code |
| then | -1 and the 15 registers (pt_regs) |

- **Entry from the kernel:** a nested NMI is told by (a) RIP inside `repeat_nmi..end_repeat_nmi`: just IRET, the outer one is about to loop anyway; (b) "NMI executing" = 1; (c) the interrupted RSP inside this IST stack with RFLAGS.DF set, the window after the exit cleared the variable (the exit sets DF just before, as a marker nothing else on that stack sets).
- **Nested:** it rewrites the "iret" frame to return to `repeat_nmi` on this stack, then IRETs. It runs no handler; the outer NMI runs again once.
- **First:** push 0, copy the frame to "outermost". **`repeat_nmi`:** set the variable to 1, copy "outermost" to "iret", push the registers, call `exc_nmi`. **Exit:** pop, `std`, clear the variable, IRET on "iret": a real return, or into `repeat_nmi` if a nested one came.
- **From user mode:** swapgs, the frame copied to the thread's stack, `exc_nmi`, return; no exit work, so interrupts never go on while NMIs are blocked.
- **FRED:** none of this; an NMI is entered like any exception.
- **Stack:** 8 KiB (`EXCEPTION_STKSZ`; 16 with KASAN), a guard below.

### Linux's C side [read, `nmi.c`]

- **A latch in software too:** per core NOT_RUNNING, EXECUTING, LATCHED; an NMI that finds it running sets LATCHED and returns; the running one loops while its decrement leaves it non-zero. CR2 saved on entry and put back on exit (the NMI may have come before a #PF handler read it), DR7 too.
- **`default_do_nmi`:** every NMI_LOCAL handler runs (all of them: two sources can share one latched NMI), summing what each claims; then, under a trylock, port 0x61's reason; then NMI_UNKNOWN handlers, then the unknown report.
- **Back to back:** two NMIs at the same RIP with more than one handler claiming the first: the second, if unclaimed, is "swallowed", counted, not reported.
- **Port 0x61** (`mach_traps.h`): read bit 7 SERR, bit 6 IOCHK; writing bit 2 clears and disables SERR (left off), bit 3 IOCHK, which is set again after 2 s (20000 × 100 µs, the watchdog touched).
- **Messages:** "NMI: PCI system error (SERR) for reason %02x on CPU %d.", "NMI: IOCK error (debug interrupt?) for reason %02x on CPU %d.", rate-limited "Uhhuh. NMI received for unknown reason %02x on CPU %d.", then "Dazed and confused, but trying to continue".
- **Settings, all off by default:** `unknown_nmi_panic` (also a boot flag), `panic_on_unrecovered_nmi`, `panic_on_io_nmi`. The sysctl doc: some systems send NMIs "for bizarre random reasons such as power management".
- **Handlers** `register_nmi_handler(type, fn, flags, name)`: an RCU list, `NMI_FLAG_FIRST` at its head; return NMI_DONE or NMI_HANDLED. Each timed: past `nmi_longest_ns`, 1 ms by default, "INFO: NMI handler (%ps) took too long to run: %lld.%03d msecs".
- **What an NMI may not do:** take a lock other than by trylock, sleep, schedule. printk writes to a lockless ring and defers the consoles while `in_nmi()`.
- **Early boot:** NMIs before the real IDT are ignored (`early_fixup_exception`).

### Across cores, for the SMP step [read]

- **Backtrace of every core:** an NMI IPI to a mask, each core prints "NMI backtrace for cpu %d" and clears its bit; the sender waits up to 10 s.
- **Stopping cores on panic:** a normal IPI, 1 s; then an NMI to the rest ("Shutting down cpus with NMI"), 10 ms; a crash's `nmi_shootdown_cpus` waits 1 s. A disabled APIC still takes NMIs.
- **Hard lockup watchdog:** a perf cycle counter's overflow NMI every `watchdog_thresh` (10 s) of busy cycles, checking an hrtimer counter moved.

### The others

| | NMI | Nesting |
|---|---|---|
| FreeBSD | IST2; GS.base and CR3 saved and set from a value at the stack's top; `nmi_handle_intr`: the stop-cores IPI first, registered handlers, then `isa_nmi` ("NMI ISA %x, EISA %x") and kdb | none; interrupts stay off so no nested IRET; `panic_on_nmi` 0xff by default (panics) [read] |
| OpenBSD | IST2; logs "NMI port 61 %x, port 70 %x" and continues | none [read] |
| Managarm | IST3; perf overflow and a watchdog; an unclaimed one logs and NMIs all other cores | none; FRED supported [read] |
| Asterinas | no IST at all; panics | [read] |
| Haiku | normal stack; panics | [read] |
| Windows | `KeRegisterNmiCallback`, newest first; unclaimed: the HAL normally bug-checks | [read] |

- **[inf]** The kernels without Linux's entry survive only while their NMI handlers never fault. That rules out perf's user call stacks from NMI (FreeBSD's hwpmc instead leaves NMI mode by a faked IRET first) and breakpoints in NMI code.

## The machine check

### The hardware [read, SDM chapter 18, APM chapter 9]

- **Present:** CPUID 1 EDX bit 7 (MCE) and 14 (MCA); Linux needs both. 0x80000007 EBX: bit 0 overflow recovery, 1 SUCCOR, 3 scalable MCA (SMCA).
- **MCG_CAP (0x179):** bits 7:0 the banks (Linux caps at 64), 8 MCG_CTL present, 9 extended registers, 10 CMCI, 11 TES, 24 SER (software error recovery), 27 LMCE.
- **MCG_STATUS (0x17a):** bit 0 RIPV (can restart at RIP), 1 EIPV (RIP is the culprit), 2 MCIP, 3 LMCE_S. **A second #MC while MCIP is set shuts the core down**, and IRET does not clear MCIP: the handler must (both manuals). An #MC with CR4.MCE clear shuts it down too.
- **MCG_CTL (0x17b):** all ones or all zeros, if present.
- **Bank i:** CTL 0x400+4i, STATUS +1, ADDR +2, MISC +3; Intel's CTL2 0x280+i (CMCI enable, bit 30; threshold 14:0).
- **STATUS:** 63 VAL, 62 OVER, 61 UC, 60 EN, 59 MISCV, 58 ADDRV, 57 PCC (context corrupt), 56 S and 55 AR (with SER), 52:38 corrected count, 31:16 model code, 15:0 MCA code; AMD: 44 DEFERRED, 43 POISON. Cleared only by writing 0 (a 1 is #GP), and undefined after power-up until first written.
- **Init (SDM example 18-1, APM 9.4):** MCG_CTL all ones; each bank's CTL all ones (Intel family 6 below model 0x1a: bank 0 left alone; AMD family 0xf: bit 10 of bank 4 off, a GART erratum); log what is valid, write STATUS 0; the #MC gate in place; CR4.MCE (bit 6) last.
- **AMD's SMCA** (Zen): banks at 0xc0002000 + 0x10n: CTL, STATUS, ADDR, MISC0, CONFIG (+4), IPID (+5), SYND (+6), DESTAT (+8), DEADDR (+9). **MCA_CONFIG bit 32 (McaX) must be set by the OS, or uncorrectable errors panic the system** (Linux's `smca_configure`). IPID names the bank's unit (memory controller, L3...); deferred errors sit in DESTAT/DEADDR.
- **Interrupts for corrected errors:** Intel's CMCI (LVT 0x2f0; Linux vector 0xf9, threshold 1); AMD's threshold (MISC counter, vector 0xf9) and deferred-error interrupts (vector 0xf4) through the extended LVT. Without them: polling. In full: `docs/research/MCE_INTERRUPTS.md`.

### Linux [read, `mce/core.c`, `severity.c`]

- **Each core at boot** (`mcheck_cpu_init`, master Dec 2026): banks counted, MCG_CTL set; the vendor's set-up (SMCA's McaX among it); leftover errors from before the last reset logged with uncorrected ones ("bootlog"); each bank's CTL written, STATUS cleared, CTL read back (0: unused); CR4.MCE last.
- **Quirks:** bootlog off on AMD before family 0x11 and Intel before the Core Yonah (family 6 model 0xe); AMD family 0xf: bank 4's bit 10 (GART); AMD family 6 (K7, 32-bit): bank 0 off. Intel's pre-Nehalem bank 0 is no longer in `core.c`'s quirks (`intel.c` not read); FreeBSD keeps it.
- **The poll's rules** (`should_log_poll_error`): corrected; uncorrected only at boot, or with SER when not enabled or UCNA (no PCC, no S); on SMCA anything valid, else a deferred error in DESTAT (read with DEADDR; DESTAT cleared, STATUS left). ADDR's bits below MISC's low bit cleared with SER; SMCA's low bit from STATUS or ADDR's top. `dont_log_ce` drops errors without a usable address. "Machine check events logged" once a record by `mce_log`'s `pr_info`, not for the bootlog's queued records (master, checked Dec 2 2026; older kernels' `mce_notify_irq` said it at most twice a minute).
- **The timer** (`mce_timer_fn`): `round_jiffies` on each deadline: to a whole second, down under a quarter past, each core 3 jiffies apart.
- **`do_machine_check`:** MCG_STATUS read; every bank graded; worst at PANIC: `mce_panic`. Intel broadcasts #MC to every core (unless LMCE_S): a rendezvous, the first core in the "Monarch", 1 s timeout (`monarch_timeout`; 0 on AMD, whose #MC is always local). Handled banks cleared; MCG_STATUS written 0, clearing MCIP.
- **Grades:** NO, DEFERRED, KEEP, SOME, AO, UC, AR, PANIC. **PANIC** for PCC, for neither RIPV nor EIPV, and for any uncorrected error in kernel code unless RIP is a copy from user memory or an exception-table entry marked safe (`copy_mc`); in user mode an AR error kills the process (`memory_failure`). AMD's table is shorter: PCC panic, deferred, corrected keep, kernel panic, else AR.
- **Polling:** each core every 5 min (`check_interval`), halved when it finds something (down to 10 ms), doubled back when not; 1 s during a storm. Logs corrected and UCNA errors, clears the banks.
- **Records:** into a lock-free pool (at least 80), then irq_work and a workqueue print them, as the #MC cannot print safely. The lines, "parsed by external tools", prefix "[Hardware Error]: ":
  - `CPU %d: Machine Check%s: %Lx Bank %d: %016Lx` (" Exception" in an #MC; MCG_STATUS; bank; STATUS)
  - `RIP%s %02x:<%016Lx> {%pS}` (" !INEXACT!" without EIPV)
  - `TSC %llx ADDR %llx MISC %llx` (+ `SYND`, `IPID` on SMCA)
  - `PROCESSOR %u:%x TIME %llu SOCKET %u APIC %x microcode %x`
- **Settings:** `mce=off` (`nomce`), `nobootlog`, `bootlog`, `dont_log_ce`, `ignore_ce`, `no_cmci`, `no_lmce`, `print_all`, a number: the Monarch timeout in µs.

### The others [read]

- **FreeBSD `mca.c`:** the same init, no boot log; #MC: RIPV means recoverable, panics otherwise, waits for the core that found the error on a broadcast; uncorrected banks left for the firmware to see; polls every 300 s from a task bound to each core; CMCI throttled at 60 s; "MCA: Bank %d, Status 0x%016llx" lines.
- **OpenBSD, Managarm, Asterinas, Haiku:** no bank handling; #MC panics.

### QEMU [read]

- **Banks:** with MCE and MCA and family ≥ 6, 10 banks, MCG_CTL present, SER; `qemu64` is family 15. No SMCA, no CMCI: those run only on real machines.
- **Injection, under TCG:** HMP `mce [-b] cpu bank status mcgstatus addr misc` (through QMP's `human-monitor-command`). Uncorrected: an #MC; uncorrected with MCIP already set or CR4.MCE clear: a triple fault ("Previous MCE still in progress"). Corrected: only the bank is written, for the poller. Broadcast needs an Intel `-cpu`.
- **NMI:** QMP `inject-nmi` goes to every core through LINT1, delivered only while LINT1 is unmasked in NMI mode, as our boot core's is.

## The plan

### NMI: Linux's nested entry

- **Why not the simpler kernels' way:** it holds only while NMI code never faults, which would bar perf's user call stacks and breakpoints in NMI code later; Linux's entry is the capable one (rule 13), and it costs only on the NMI path. FRED's simple entry replaces it on CPUs that have FRED, a later step.
- **Entry:** Linux's frames and checks, our own assembly; only the kernel-mode path until user mode (phase 4).
- **C side:** the per-core latch and CR2; handlers registered in one list (none yet, the SMP step adds the stop and backtrace ones); port 0x61's two reasons; Linux's messages; continue by default, `unknown_nmi_panic`, `panic_on_unrecovered_nmi`, `panic_on_io_nmi` as settings. Each handler timed against 1 ms.
- **Logging:** an NMI or #MC cannot write the log (no lock can be taken, and it may have interrupted a write). Their lines go to a small per-core queue, written to the log by a self-IPI on `VECTOR_IRQ_WORK` once they return, Linux's MCE pool and irq_work. A panic writes directly, as now.
- **Cost:** nothing until an NMI comes.

### Machine checks

- **Init per core:** Linux's order, SMCA's addresses and McaX on AMD, the old-CPU quirks (the SDM's pre-Nehalem bank 0, AMD's GART bit), leftovers logged. Built in `mca-poll`: `docs/architecture/mce.md`.
- **#MC:** banks read and graded by Linux's tables (Intel's and AMD's) with no user mode yet, so an uncorrected error in the kernel panics; corrected and deferred ones logged; banks and MCIP cleared; Linux's "[Hardware Error]" lines. The Monarch rendezvous comes with the SMP step.
- **Polling:** every 5 minutes, adaptive as Linux's, on the kernel's timer. **Cost:** one wake a core every 5 minutes, a few dozen MSR reads (microseconds): idle is not quite free. CMCI and AMD's interrupts remove it where present, polling staying as the fallback (QEMU): built in `mce-interrupts` (`docs/research/MCE_INTERRUPTS.md`).
- **Settings:** `mce=off`, `nomce`, `mce=nobootlog`, `mce=dont_log_ce`, `mce=ignore_ce`, `mce=print_all`.

### Tests

- **Unit:** the latch, the handlers, port 0x61's decoding, the messages and settings, the severity tables, the record lines, the poll interval. The entry's nesting checks end in IRET, which the Windows tests cannot run: a boot test covers them.
- **Boot:** QEMU's monitor `nmi`: "Uhhuh" logged, the kernel goes on. A nested NMI: a test handler sends itself an NMI, then runs an IRET to itself (FreeBSD's hwpmc way out of NMI mode), which unblocks; the second must run after the first, not inside it. `mce` injected corrected: the poller logs it; uncorrected with PCC: "Fatal machine check" panic; a second while MCIP is set would triple-fault, so MCIP cleared is proven by two in a row.
