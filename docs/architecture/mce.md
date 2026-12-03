# Machine checks

Covers: `src/mce/`

The CPU's own error reports, its machine-check banks: set up on each core, the errors left from before the reset logged, corrected errors taken by interrupt where the CPU has one and polled where not, and the machine-check exception (#MC) handled, as Linux's machine-check code (its arch/x86/kernel/cpu/mce folder). Why it is built so, with Linux's functions and the manuals' sections: `docs/research/NMI_MCE.md` and `docs/research/MCE_INTERRUPTS.md`; its tests are `tests/mce_test.c`, `tests/mce_interrupts_test.c` and the `boot-mce-*-test`s.

## Two halves

- **`src/mce/mce.h`, pure:** the set-up, the interrupts (`cmci.c`, `amd_threshold.c`), storms (`storm.c`), the poll, the grades (`severity.c`), the #MC's decisions, the records and their lines, the settings, the poll's interval. It reaches the hardware only through `struct MceOps` (MSRs, CR4.MCE, the local APIC's registers, the TSC), so the tests run it on fake MSRs and APICs; `src/mce/internal.h` holds what its files share.
- **`src/mce/kernel_mce.h`, the kernel's:** each core's `struct MceCore` in its per-core data (`docs/architecture/per-core.md`) on the real MSRs and APIC, its CPU read from CPUID, the interrupts' handlers (vectors 0xf9 and 0xf4), its poll on the kernel's timer, the #MC's entry. `mceStart` runs once the #MC's IST stack exists and sets the handlers, sealed read-only after init; each other core runs `mceStartThisCore` for its own banks (`docs/architecture/smp.md`); `mceStartPolling` runs on each core once its APIC and timer run: the interrupts set up (`mceStartInterrupts`), then the poll armed if any bank needs one.
- **Layer 8,** above `time/`, as the poll needs the timer (`docs/LAYOUT.md`).

## Setting up a core

`mceStartCore`, Linux's `mcheck_cpu_init` in its order:

- **Nothing** with `mce=off` (or `nomce`), or without CPUID's MCE and MCA.
- **The banks counted** from MCG_CAP, at most 64 (`Using only 64 machine check banks out of N`); MCG_CTL written all ones where MCG_CAP says it exists.
- **The vendor's:** Intel's family 6 before Nehalem (model 0x1a) never has bank 0's CTL written, reserved there (SDM 18.3.2.1); AMD family 15 (K8) has bank 4's bit 10 left off, a GART erratum; on SMCA (Zen) each bank's MCA_CONFIG gets McaX (bit 32), without which uncorrected errors bring the system down, and the bank notes whether its address's low bit is in STATUS and whether PADDRV counts.
- **The bootlog:** every bank's error left from before the reset logged, uncorrected ones too, and cleared. On by default but on AMD before family 0x11 and Intel before the Core Yonah (family 6 model 0xe), whose banks may hold junk; `mce=bootlog` and `mce=nobootlog` decide instead. QEMU's `qemu64` is AMD family 15: off.
- **Each bank** written CTL, STATUS cleared, CTL read back: 0 is a bank that is not there.
- **The #MC's handler first** (`exceptionsSetMachineCheck`, read-only once the boot seals its data), **CR4.MCE last:** from then a machine check is an #MC, handled below, instead of shutting the core down.
- **The interrupts come later,** once the core's APIC runs (`mceStartInterrupts`, below): the APIC's bring-up masks every LVT entry, and Linux's APIC is up before its banks too.

## Interrupts for corrected errors

`mceStartInterrupts`, Linux's CMCI and AMD halves of `mce_intel_feature_init` and `mce_amd_feature_init`. Each bank is in up to three sets a core: `pollBanks` (the timer's), `thresholdBanks` (vector 0xf9's handler reads them), `deferredBanks` (0xf4's).

- **Intel's CMCI** (`cmci.c`, Linux's `cmci_discover`): with MCG_CAP's CMCI and the APIC's CMCI entry, not with `mce=no_cmci` or `mce=ignore_ce`. Under one lock all cores share, each bank's CTL2 gets CMCI on (bit 30) and threshold 1 (firmware's with `mce=bios_cmci_threshold`). A bank whose CMCI is already on is another core's: neither claimed nor polled here. One where the bit does not stick stays polled and never storms. Then LVT 0x2f0 takes vector 0xf9, and the claimed banks are read once for what came before.
- **AMD's** (`amd_threshold.c`): on Zen with SUCCOR, the two extended LVT entries firmware names in MSR 0xc0000410 take 0xf9 and 0xf4; each bank's MCA_CONFIG asks for the threshold interrupt (IntEn) and deferred errors to the APIC, unless firmware sent them elsewhere. Each free counter in MISC0 and SMCA's MISC1-4 (not firmware's, LOCKED) is set to interrupt at its next error and counts on. Before Zen, MISC0 alone: the entry it names, set up by the first block and checked against the others with Linux's `FW_BUG` lines; the next blocks wait for MSR reads that may fault (the roadmap's phase 4). Linux's two quirks turn off bad counters: family 15h's bank 4, family 17h models 10h-2Fh's IF bank.
- **Where we differ:** AMD's counters count to 1, not Linux's 4095. A counter counts every error its bank logs, so a bank whose MISC0 interrupts leaves the poll, which Linux keeps for every AMD bank.
- **The extended LVT entries** are shared: each offset carries one vector on every core (`struct MceShared`, Linux's `eilvt_offsets`); another vector there, on another core or this one, is firmware's bug, logged as Linux's, and that interrupt stays off.
- **After an error is cleared** AMD's counters of that bank start again, overflow cleared (Linux's `amd_clear_bank`).
- **One line,** ours: `mce: CPU 0: 10 banks, 9 by interrupt, 1 polled every 300 s`; `10 banks, polled every 300 s` without interrupts (QEMU), `10 banks, 10 by interrupt` with no poll, `(SMCA)` after the count on Zen, `not polled` with `mce=ignore_ce`.

## Storms

`storm.c`, Linux's `mce_track_storm`, on every read of a bank but those whose CMCI would not turn on, unless `mce=no_cmci`:

- **A history a bank:** a bit a second since its last read, 1 for a corrected error (not AMD's deferred); a read 64 s or more after the last clears it.
- **5 errors in it begin a storm** (`CPU0 BANK2 CMCI storm detected`, without `mce: `, as Linux's `printk_deferred`): CMCI's threshold raised to 32749, or AMD's counter interrupts turned off; the bank polled each second.
- **30 quiet polls end it** (`... CMCI storm subsided`): the threshold or interrupt back, the bank off the poll if its interrupt covers it, the interval back to its longest. A polled bank storms too, polled each second meanwhile.
- **A bank left storming by its last owner** (CTL2 at 32749) storms on (`mce: CPU0 BANK3 CMCI inherited storm`), its history full.

## The poll

`mcePollBanks`, Linux's `machine_check_poll`, over each bank of a set whose CTL is not 0: the timer's `pollBanks` (`mcePoll`), the interrupts' sets with the TSC read (`mceThresholdInterrupt`, `mceDeferredInterrupt`), every bank for the bootlog. Each bank read is tracked for storms first:

| Bank's STATUS | Logged |
|---|---|
| Not valid | No; on SMCA, DESTAT is read instead, and a valid deferred error there is logged from DESTAT and DEADDR |
| Corrected | Yes |
| Uncorrected | At boot (the bootlog) yes; on SMCA yes; with SER (Linux's `ser_should_log_poll_error`) when not enabled, or needing no action (no PCC, no S: UCNA); else no, and the bank is left for the #MC |

- **What is read:** MISC when MISCV, ADDR when ADDRV, the address's bits below MISC's lowest valid bit cleared (with SER) or below SMCA's low bit; on SMCA, IPID, and SYND, SYND1, SYND2 when SYNDV.
- **Cleared** once logged: STATUS written 0; on SMCA a deferred error's DESTAT, and STATUS left when the error came from DESTAT.
- **`mce=dont_log_ce`:** an error without a usable address is cleared but not logged. Usable on Intel: MISC valid, a physical address, at most a page fine; on AMD: legacy bank 4's DRAM ECC, SMCA's PADDRV where the bank has it, else poison.

## The lines

Linux's, which tools such as `mcelog` and `rasdaemon` parse, each `mce: [Hardware Error]: ` first:

```
Machine check events logged
CPU 0: Machine Check: 0 Bank 1: 9000000000000000
TSC 0 ADDR 12345fc0 MISC 86
PROCESSOR 2:60fb1 TIME 0 SOCKET 0 APIC 0 microcode 1000065
Run the above through 'mcelog --ascii'
```

- **`Machine check events logged`** (info) once a record, not rate-limited, as Linux's `mce_log`; the bootlog's records go without it, queued as Linux's `MCP_QUEUE_LOG`.
- **The record** at emergency level, as Linux's `__print_mce`: ` Exception` after `Machine Check` during an #MC; `TSC`, then `ADDR`, `MISC` and SMCA's `SYND`, `SYND1`, `SYND2`, `IPID` when not 0. The poll reads no TSC, as Linux's.
- **`PROCESSOR`** is Linux's vendor number (0 Intel, 2 AMD) and CPUID 1's EAX. `TIME` is 0 until a real-time clock is read and `SOCKET` 0 until the topology is (the SMP step); no PPIN.
- **The mcelog hint** only off AMD, rate-limited, as Linux's.
- **Every record is printed:** Linux prints those no consumer (EDAC, its error collector) claimed, all with `mce=print_all`; there are no consumers yet.
- **`RIP`,** Linux's, after the first line of an #MC's record when MCG_STATUS says RIP means something: ` !INEXACT!` without EIPV, the symbol in braces as `%pS` in the kernel's code, `RIP !INEXACT! 10:<ffffffff80003992> {kernelMainOnOwnStack+0x3a2/0x76e}`.
- **Straight into the log:** the poll runs from the timer's interrupt, which may write it. The #MC cannot, as it may have come in the middle of a write: it keeps its records (below).

## The #MC

`mceHandle`, Linux's `do_machine_check`, on the #MC's own stack:

- **Gather:** MCG_STATUS, RIP and CS from the frame when RIPV or EIPV says they mean something, the TSC.
- **First look** (`mce_no_way_out`): each valid bank graded until one is a panic; the valid banks marked, so banks past a fatal one are not scanned, as Linux's.
- **Local or broadcast:** AMD's #MC is always the core's own; Intel's too when MCG_STATUS has LMCE_S. A fatal local one panics at once: `Fatal local machine check`.
- **The scan** (`__mc_scan_banks`): each valid bank's signalled error (S with SER, else UC) graded; corrected, deferred and UCNA ones left for the poll unless the core must panic; "not enabled" cleared but ignored; the others queued and their banks cleared.
- **Intel's broadcast** reaches every core at once; they meet before and after the scan (`src/mce/rendezvous.c`, Linux's `mce_start` and `mce_end`), below.
- **Then** a local error found fatal only by the scan is `Local fatal machine check!`; MCG_STATUS is written 0, clearing MCIP, so the next #MC does not shut the core down.
- **On a panic** the banks are left as found, for the firmware and the next boot's bootlog. The log goes to panic mode, `mcePanicReport` prints Linux's `mce_panic` lines (the queued records, corrected first, then uncorrected but the final, then the final, then `Machine check: <grade's message>`), and the panic's call stack starts at the interrupted code.
- **Where we differ, until processes (phase 4):** an action-required error from user mode, which Linux answers with a SIGBUS or by taking the page off (`kill_me_maybe`), panics `Machine check in user mode before processes`; there is no user mode yet to come from. Kernel code that recovers (Linux's `copy_mc` and MCE-safe exception-table entries) does not exist yet either, so `MceRegisters.recoverable` is always false.

## The broadcast's rendezvous

Linux's counters, shared by every core in one `MceRendezvous` (research: `docs/research/NMI_CORES.md`):

- **Arrive:** the core's no_way_out added to `globalNwo`, its order taken from `callin` (1 is the Monarch), its bit cleared from `missing`. All wait until `callin` is the online count.
- **Scan in turn:** the Monarch sets `executing` to 1; each other core waits until it reaches its order, so a bank two cores share is seen by the first alone, which clears it. Each takes `globalNwo` back: one core's fatal error makes every core's scan take even its corrected errors, left in the banks.
- **Reign** (`mce_reign`): each core leaves its worst grade and that record in its own `MceCore.seen` (Linux's per-cpu `hw_errs_seen`) and moves `executing` on. The Monarch waits until `executing` passes the online count, then grades every core: the worst at panic is `Fatal machine check`, with that core's record and CPU; nothing anywhere is `Fatal machine check from unknown source`. Else it forgets every core's worst and resets the counters, `executing` last, which lets the others go.
- **Timeouts** (`monarch_timeout`, `mceMonarchTimeout_ns`): 1 s on Intel from the Core Yonah, 0 elsewhere, `mce=<µs>` over both; each of the two meetings has the whole time. Linux's messages: `Timeout: Not all CPUs entered broadcast exception handler`, `Subject CPUs unable to finish`, `Monarch CPU unable to finish`, `Monarch CPU did not finish machine check processing`, after `CPUs not responding to MCE broadcast (may include false positives): 1-3` when cores still online never came. With 0 there is no meeting: each core's own fatal error is `Fatal machine check on current CPU`, and nothing found goes on.
- **Where we differ:** Linux counts 100 ns spins (`ndelay(SPINUNIT)`), which a virtual machine stretches; ours reads the kernel's clock, so the tests' clock is fake.
- **One panic** (Linux's `mce_panicked`): the first core to reach the #MC's panic panics; a later one, or one still waiting when it does, waits 5 s with interrupts on (Linux's `wait_for_panic`), so the panic's stop vector halts it, then panics `Panicing machine check CPU died`. The panicking core's report prints every core's queued records.
- **Offline cores stay out** (Linux's `mce_check_crashing_cpu`): a core stopped by a panic, or not yet up, clears MCIP and returns at once when RIPV says it can; it is never counted, so nobody waits for it.
- **Cost:** nothing until a broadcast #MC; a bit and a pointer a possible core (`kernel_mce.c`'s table of every core's banks).
- **Tests:** `mce_rendezvous_test.c` plays the other cores in a script at each pause of the real core's waits; `mce_rendezvous_cores_test.c` races four threads; `boot-mce-broadcast-test` and `boot-mce-broadcast-panic-test` use QEMU's `mce -b`, which gives the other cores bank 1 with VAL and UC alone (QEMU's `cpu_x86_inject_mce`), not signalled, so no record of theirs.

## The grades

`mceSeverity`, Linux's `severity.c`, worst last: none, deferred (UCNA too), keep, some, action optional, uncorrected, action required, panic.

- **Where the error hit** (`mceErrorContext`, `error_context`): user mode by CS's ring; the kernel when RIP cannot be trusted (not both RIPV and EIPV); else the kernel's recoverable code when RIP is in it.
- **AMD's** (`mce_severity_amd`): PCC a panic; deferred; corrected kept; an overflow without CPUID's overflow recovery, or any uncorrected error without SUCCOR, a panic; in the kernel a panic; else action required.
- **Intel's,** a table of Linux's 28 rules, the first matching wins: a rule names STATUS and MCG_STATUS bits, whether SER is needed, where the error hit, inside an #MC or not, and for Skylake-X's patrol scrub the model, stepping and banks. Linux's memory-failure rules are in, so taking pages off later changes no grade. Where we differ: its two rules for SEAM non-root mode (inside a TDX guest) are left out, as this kernel is no TDX host.

## The records pool

Linux's `mce_gen_pool`, a core's: the #MC queues its records in a ring of 64 (`MCE_BANKS_MOST`, as one #MC queues at most one a bank), and irq work prints them (`mceDrain`) once it has returned, in Linux's lines.

- **No lock:** only the #MC moves the ring's tail and only the drain its head; an #MC cannot come twice at once, as a second shuts the core down.
- **Full:** a record is lost, and the drain first says `MCE records pool full!`, rate-limited, Linux's words.

## The interval

Linux's `mce_timer_fn`, on the kernel's timer (`docs/architecture/time.md`):

- **5 minutes** (`MCE_CHECK_INTERVAL_S`) at first; halved after a poll that logged something, down to 10 ms; doubled after one that did not, back up to 5 minutes.
- **Rounded to a whole second,** Linux's `round_jiffies`: down when under a quarter past it, else up, each core 3 ms apart; unrounded when that would not be in the future. A core's wakes bunch; the boot test's poll lands at 2.000 s.
- **Each second while a bank storms,** the interval kept meanwhile; an interrupt that starts a storm moves the timer sooner, never later, as Linux's `__start_timer`.
- **None** with `mce=ignore_ce` or `mce.check_interval=0`, and none while every bank interrupts (`mcePollDelay` 0). Where we differ: Linux's timer runs each interval even then, polling nothing.

## Settings

| Setting | Does |
|---|---|
| `mce=off`, `nomce` | No banks set up, CR4.MCE left clear |
| `mce=bootlog`, `mce=nobootlog` | The leftovers logged or not, whatever the CPU |
| `mce=dont_log_ce` | Errors without a usable address cleared, not logged |
| `mce=ignore_ce` | No poll, no CMCI (AMD's interrupts stay, as Linux's) |
| `mce=print_all` | Every record printed: already so |
| `mce=no_cmci` | No CMCI and no storm tracking; the banks polled |
| `mce=bios_cmci_threshold` | Firmware's CMCI threshold kept, 1 where it set none |
| `mce=<µs>` | The Monarch's timeout; 0, no rendezvous |
| `mce=no_lmce`, `mce=recovery` | Kept for the steps they belong to: local machine checks, the #MC's recovery |
| `mce.check_interval=` | Ours, seconds: Linux sets it in sysfs; its dot makes Linux ignore it as a module's |

- **Each `mce=` word adds,** as Linux's `mcheck_enable` runs once a word: `mce=dont_log_ce mce=nobootlog` sets both. A bare `mce` (the 32-bit Pentium's switch) does nothing; an unknown word is refused as any bad value, where Linux passes it to init (`docs/architecture/settings.md`).

## Cost

- **Where every bank interrupts** (CMCI, or AMD's counters): nothing while no error comes, not even a timer wake; an interrupt, a few MSR reads and the lines for each error; a poll a second for a storming bank.
- **Where banks are polled** (QEMU, CPUs without the interrupts, banks firmware keeps): one timer wake a core each interval, 5 minutes while nothing is found, and one MSR read an empty bank (two on SMCA: STATUS, then DESTAT): microseconds. A bank holding an error adds up to six more.
- **Nothing** with `mce=off`; no poll with `mce=ignore_ce`. The #MC costs nothing until one comes; the pool is 64 records of about 100 bytes a core, the storm history 18 bytes a bank.
