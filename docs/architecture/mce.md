# Machine checks

Covers: `src/mce/`

The CPU's own error reports, its machine-check banks: set up on each core, the errors left from before the reset logged, and polled for corrected errors, as Linux's machine-check code (its arch/x86/kernel/cpu/mce folder). The #MC handler is the roadmap's next stage. Why it is built so, with Linux's functions and the manuals' sections: `docs/research/NMI_MCE.md`; its tests are `tests/mce_test.c` and `boot-mce-poll-test`.

## Two halves

- **`src/mce/mce.h`, pure:** the set-up, the poll, the records and their lines, the settings, the poll's interval. It reaches the hardware only through `struct MceOps` (an MSR read, an MSR write, CR4.MCE set), so the tests run it on a table of fake MSRs.
- **`src/mce/kernel_mce.h`, the kernel's:** the boot core's `struct MceCore` on the real MSRs, its CPU read from CPUID, its poll on the kernel's timer. `mceStart` runs once the #MC's IST stack exists, `mceStartPolling` once the timer runs.
- **Layer 8,** above `time/`, as the poll needs the timer (`docs/LAYOUT.md`).

## Setting up a core

`mceStartCore`, Linux's `mcheck_cpu_init` in its order:

- **Nothing** with `mce=off` (or `nomce`), or without CPUID's MCE and MCA.
- **The banks counted** from MCG_CAP, at most 64 (`Using only 64 machine check banks out of N`); MCG_CTL written all ones where MCG_CAP says it exists.
- **The vendor's:** Intel's family 6 before Nehalem (model 0x1a) never has bank 0's CTL written, reserved there (SDM 18.3.2.1); AMD family 15 (K8) has bank 4's bit 10 left off, a GART erratum; on SMCA (Zen) each bank's MCA_CONFIG gets McaX (bit 32), without which uncorrected errors bring the system down, and the bank notes whether its address's low bit is in STATUS and whether PADDRV counts.
- **The bootlog:** every bank's error left from before the reset logged, uncorrected ones too, and cleared. On by default but on AMD before family 0x11 and Intel before the Core Yonah (family 6 model 0xe), whose banks may hold junk; `mce=bootlog` and `mce=nobootlog` decide instead. QEMU's `qemu64` is AMD family 15: off.
- **Each bank** written CTL, STATUS cleared, CTL read back: 0 is a bank that is not there.
- **CR4.MCE last:** from then a machine check is an #MC, which panics through the exception table until the next stage, instead of shutting the core down.
- **One line,** ours: `mce: CPU 0: 10 banks, polled every 300 s` (`(SMCA)` after the count on Zen; `not polled` with `mce=ignore_ce`).

## The poll

`mcePoll`, Linux's `machine_check_poll`, over each bank whose CTL is not 0:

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

- **`Machine check events logged`** (info) at most twice a minute, Linux's `mce_notify_irq`; then `mce_notify_irq: N callbacks suppressed`.
- **The record** at emergency level, as Linux's `__print_mce`: ` Exception` after `Machine Check` during an #MC; `TSC`, then `ADDR`, `MISC` and SMCA's `SYND`, `SYND1`, `SYND2`, `IPID` when not 0. The poll reads no TSC, as Linux's.
- **`PROCESSOR`** is Linux's vendor number (0 Intel, 2 AMD) and CPUID 1's EAX. `TIME` is 0 until a real-time clock is read and `SOCKET` 0 until the topology is (the SMP step); no PPIN.
- **The mcelog hint** only off AMD, rate-limited, as Linux's.
- **Every record is printed:** Linux prints those no consumer (EDAC, its error collector) claimed, all with `mce=print_all`; there are no consumers yet.
- **Straight into the log:** the poll runs from the timer's interrupt, which may write it. The #MC cannot, so its lines will go to the deferred log (`docs/architecture/log.md`).

## The interval

Linux's `mce_timer_fn`, on the kernel's timer (`docs/architecture/time.md`):

- **5 minutes** (`MCE_CHECK_INTERVAL_S`) at first; halved after a poll that logged something, down to 10 ms; doubled after one that did not, back up to 5 minutes.
- **Rounded to a whole second,** Linux's `round_jiffies`: down when under a quarter past it, else up, each core 3 ms apart; unrounded when that would not be in the future. A core's wakes bunch; the boot test's poll lands at 2.000 s.
- **None** with `mce=ignore_ce` or `mce.check_interval=0`.

## Settings

| Setting | Does |
|---|---|
| `mce=off`, `nomce` | No banks set up, CR4.MCE left clear |
| `mce=bootlog`, `mce=nobootlog` | The leftovers logged or not, whatever the CPU |
| `mce=dont_log_ce` | Errors without a usable address cleared, not logged |
| `mce=ignore_ce` | No poll |
| `mce=print_all` | Every record printed: already so |
| `mce=no_cmci`, `mce=no_lmce`, `mce=bios_cmci_threshold`, `mce=recovery`, `mce=<µs>` | Kept for the steps they belong to: CMCI, local machine checks, the #MC's recovery, the Monarch's timeout |
| `mce.check_interval=` | Ours, seconds: Linux sets it in sysfs; its dot makes Linux ignore it as a module's |

- **Each `mce=` word adds,** as Linux's `mcheck_enable` runs once a word: `mce=dont_log_ce mce=nobootlog` sets both. A bare `mce` (the 32-bit Pentium's switch) does nothing; an unknown word is refused as any bad value, where Linux passes it to init (`docs/architecture/settings.md`).

## Cost

One timer wake a core each interval, 5 minutes while nothing is found, and one MSR read an empty bank (two on SMCA: STATUS, then DESTAT): microseconds. A bank holding an error adds up to six more. Nothing with `mce=off` or `mce=ignore_ce`. Intel's CMCI and AMD's threshold interrupts will report corrected errors without waiting, on the real machines (the roadmap's step); the poll stays for QEMU and for banks they do not cover.
