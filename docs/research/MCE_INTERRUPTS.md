# Corrected errors by interrupt

Machine-check banks record errors the CPU fixed itself (a flipped bit in a cache or RAM line, corrected by its code). Our banks were read by a poll every 5 minutes (`docs/research/NMI_MCE.md`), which wakes an idle core and leaves an error unseen for minutes. Both vendors can interrupt instead. Researched Dec 3, 2026.

## Sources

- **Linux master:** `arch/x86/kernel/cpu/mce/intel.c` (CMCI), `amd.c` (threshold, deferred), `threshold.c` (storms), `internal.h` (constants), `core.c` (the poll's timer, `mce=` words); `arch/x86/kernel/apic/apic.c` (the extended LVT); `asm/irq_vectors.h`, `asm/apicdef.h` (numbers).
- **FreeBSD:** `sys/x86/x86/mca.c`.
- **AMD:** BKDG family 10h (31116), family 15h models 30h-3Fh (49125), family 17h OSRR (56255), APM vol. 2 (24593) table 16-6.
- **Intel:** SDM vol. 3 chapter 18 (CTL2, CMCI).

## Intel's CMCI

- **There when:** Intel, not `mce=no_cmci` or `mce=ignore_ce`, MCG_CAP bit 10, and the local APIC's highest LVT index at least 6 (Linux's `cmci_supported`).
- **A bank's CTL2** (0x280 + bank): bit 30 turns CMCI on, bits 14:0 hold the threshold, the corrected errors counted before it fires.
- **Claiming a bank** (`cmci_discover`, under one lock for all cores): a bank whose bit 30 is already set is another core's (banks can be shared, the L3's), neither claimed nor polled. Otherwise the bit is written and read back: it sticks, the bank is this core's and leaves the poll; it does not, the bank has no CMCI and stays polled (`poll_only`, never storms).
- **Threshold:** 1 (`CMCI_THRESHOLD`); with `mce=bios_cmci_threshold` firmware's, 1 where it left 0, with two `pr_info_once` lines. A bank found at the storm threshold (32749) was left storming by its last owner: `CPU%d BANK%d CMCI inherited storm`.
- **The interrupt:** LVT 0x2f0, vector 0xf9 (`THRESHOLD_APIC_VECTOR`), fixed delivery, unmasked; its handler polls only the core's own banks with a TSC stamp (`intel_threshold_interrupt`). Once on, `cmci_recheck` polls them once for what came before.
- **Linux's timer keeps running** every 5 minutes even when every bank is claimed: it then polls nothing (`core.c`, `mce_timer_fn`).
- **FreeBSD** claims the same way, probes the threshold's most by writing 0x7fff, and doubles the threshold when CMCIs come within 60 s; its poll every 300 s lowers it.

## AMD's threshold and deferred interrupts

- **Counters** in each bank's MISC registers (`amd.c`): valid (63), counter present (62), firmware's (61), can interrupt (60), extended LVT offset (55:52), counting (51), interrupt type (50:49, 1 the APIC), overflow (48), the count (43:32). SMCA's next blocks are MISC1-4 (0xc000200a + 0x10 bank ...) while the low word's top byte points on; older CPUs' from 0xc0000400, firmware's pointer.
- **When it fires:** "Ovrflw: set by hardware when ErrCnt transitions from FFEh to FFFh", the counter never wraps; software writes 0xfff minus the errors wanted (BKDG 31116, 49125, OSRR 56255). A count of 0 (writing 0xfff) is not supported.
- **What it counts:** "Counts are incremented for corrected, deferred, and uncorrected errors" (OSRR 3.15, BKDG 2.15.1.7): every error the bank logs. On family 15h, banks 0, 1, 2 and 5 count but cannot interrupt (IntP clear).
- **Linux's limit is 4095** (`THRESHOLD_MAX`, unless APEI gives one): the first interrupt after 4095 errors, and it polls every AMD bank anyway. FreeBSD sets 1, raising it as CMCIs come fast.
- **SMCA's two entries** come from MSR 0xc0000410 (`MSR_CU_DEF_ERR`): threshold offset 15:12, deferred 7:4, set up only with SUCCOR (`smca_enable_interrupt_vectors`). Each bank's MCA_CONFIG: IntPresent (10) and IntEn (40) for the threshold; DeferredIntTypeSupported (5) and DeferredIntType (38:37, 1 the APIC) left alone where firmware set it. The deferred handler polls its banks (vector 0xf4, `DEFERRED_ERROR_VECTOR`).
- **Before Zen** the offset is the one MISC names; the first block sets it up, the others are checked against it (`lvt_off_valid`, `FW_BUG` lines). Bank 4 (the northbridge's) can always interrupt.
- **Quirks** (`disable_err_thresholding`): family 15h bank 4's counters (0x413, 0xc0000408) and family 17h models 10h-2Fh's IF bank (erratum 1114) get CNTP cleared, with HWCR's McStatusWrEn (bit 18) on meanwhile.
- **After a bank is cleared** (`amd_clear_bank`) its counters start again, overflow cleared.

## The extended LVT

- **Four entries** at APIC 0x500 + 0x10 n (`APIC_EILVT_NR_MAX`; K8 had offset 0 only). In x2APIC mode MSRs 0x850-0x853 (APM vol. 2 table 16-6); others in 0x800-0x8ff fault.
- **Shared by every core** (`reserve_eilvt_offset`): an offset carries one vector on all cores; a masked entry is free. Otherwise `FW_BUG` "already in use for vector 0x%x on another cpu" (-EINVAL), or "on this cpu" when the core's own register holds another vector (-EBUSY). "LVT offset %d assigned for vector 0x%02x" when newly taken.
- **AMD's 2026 patches** read the entry count from the extended APIC feature register (0x400, bits 23:16); Linux master still uses 4.

## Storms

A failing part can raise thousands of corrected errors a second. Linux's `mce_track_storm` (`threshold.c`), on every poll of a bank, empty ones included, unless `mce=no_cmci`:

- **History:** a 64-bit word a bank, shifted by the seconds since the bank was last read plus one (one a poll during a storm); a gap of 64 or more clears it. Bit 0 set for a valid corrected error (`mce_is_correctable`: not UC, not AMD's deferred).
- **Begins** at 5 set bits (`STORM_BEGIN_THRESHOLD`): `CPU%d BANK%d CMCI storm detected`; Intel's threshold raised to 32749, AMD's counter interrupt turned off; the bank polled each second.
- **Ends** after 30 polls without an error (`STORM_END_POLL_THRESHOLD`, bits 29:0 clear): `CPU%d BANK%d CMCI storm subsided`; threshold or interrupt back, the interval back to 5 minutes.
- **The storm lines** are `printk_deferred`, without `mce: `; the others are `pr_*`, with it (`internal.h`'s `pr_fmt`).
- **FreeBSD** has no storm mode: its threshold doubling is the damping.

## The plan (built in `mce-interrupts`)

- **Intel's CMCI as Linux's**, with the threshold written only to banks the core owns (Linux's `cmci_set_threshold` writes any bank's CTL2, which a CPU without CMCI does not have).
- **AMD's counters count to 1, not 4095**, so every error interrupts at once and a bank whose MISC0 interrupts needs no poll; storms bound the cost. Pre-Zen CPUs use MISC0 alone until MSR reads may fault (Linux's `rdmsr_safe`, the exception table: a phase 4 line).
- **No poll timer while every bank interrupts:** the one place we keep Linux's work but drop its idle wake.
- **After the APIC:** our boot brings the banks up before the APIC, whose bring-up masks every LVT, so the interrupts are set up once the APIC runs, as Linux's order has it; the CMCI recheck then follows the bootlog.
- **Cost:** nothing while no error comes; one interrupt and a few MSR reads an error; one poll a second for a storming bank. Testable only on real machines: QEMU has neither CMCI nor AMD's counters.
