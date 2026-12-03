# MTRRs on every core

The MTRRs (memory type range registers) tell each core how to cache each physical range: RAM write-back, device holes uncached. Firmware sets them on every core; Limine used to copy the boot core's onto the others, and since our own trampoline nothing does. Linux checks and copies them on each core it starts. From Linux, Limine, FreeBSD, OpenBSD and Haiku. Written Dec 3, 2026, before the code.

Tags: **[read]** is stated in a source, **[inf]** is our inference, **[unverified]** was recalled, second-hand or from a search snippet.

## Sources

- Linux (torvalds/linux master, Dec 3 2026): `arch/x86/kernel/cpu/cacheinfo.c`, `cpu/mtrr/generic.c`, `cpu/mtrr/mtrr.c`, `arch/x86/kernel/smpboot.c`.
- Limine (trunk): `common/sys/smp.c`, `common/mm/mtrr.c`, `common/sys/smp_trampoline.asm_x86`. FreeBSD (main): `sys/x86/x86/x86_mem.c`, `mp_x86.c`. OpenBSD (master): `sys/arch/amd64/amd64/amd64_mem.c`. Haiku (master): `src/system/kernel/arch/x86/arch_cpu.cpp`, `src/add-ons/kernel/cpu/x86/generic_x86.cpp`.
- Intel SDM vol. 3A ("MTRR Considerations in MP Systems", the state after INIT) and AMD's APM: not read this time [unverified].

## Why a core's MTRRs can differ

- **INIT keeps them:** power-on and RESET clear the MTRRs, INIT leaves them as they were [unverified, SDM's table of state after INIT]. So a core we wake has whatever firmware wrote on it, which is right on a good machine.
- **Not in QEMU** [read, qemu master `target/i386/cpu.c`, `helper.c`]: INIT runs `cpu_reset`, whose `x86_cpu_reset_hold` zeroes `mtrr_deftype`, `mtrr_var` and `mtrr_fixed` ("SDM 11.11.5 requires ... E = 0 ... For simplification, zero it all"); `do_cpu_init` restores only the fields between `start_init_save` and `end_init_save`, which the MTRRs lie outside. So every core QEMU's INIT wakes runs with its MTRRs off until copied; seen in our first boot: all three of Linux's warnings. Under KVM, whether KVM's own state survives INIT was not checked.
- **Firmware bugs:** Linux's warning names the case, `mtrr: probably your BIOS does not setup all CPUs.` [read]. Two cores caching one range differently can lose coherence: the SDM asks every core to hold the same MTRRs [unverified].
- **AMD's `MtrrFixDramModEn`** (SYSCFG bit 19): firmware should set it while writing the fixed ranges, then clear it; Linux clears it on each core when left set, at error level, `[Firmware Warn]: MTRR: CPU 2: SYSCFG[MtrrFixDramModEn] not cleared by BIOS, clearing this bit` (`k8_check_syscfg_dram_mod_en`, AMD family 0xf and later, not under SEV-SNP's host) [read].

## Linux [read]

- **The boot core's state** (`mtrr_bp_init`, `get_mtrr_state`): MTRRcap's count of variable pairs (`VCNT`) and whether fixed ranges exist (`FIX`); the 11 fixed MSRs (`fix64K_00000`, two `fix16K`, eight `fix4K`), each pair's base and mask, the default type. Without the MTRR feature, `MTRRs disabled (not available)`; with MTRRdefType's enable bit clear, `MTRRs disabled by BIOS`, and no core is touched. SEV-SNP, TDX, Xen PV and isolated Hyper-V guests get a fixed state and `MTRRs set to read-only`.
- **Each core** (`cache_cpu_init`), interrupts off: `cache_disable`, `mtrr_generic_set_state`, `cache_enable`, then the PAT.
- **`cache_disable`:** CR0.CD on, NW off ("the no-fill cache mode"); `wbinvd` unless CPUID's self-snoop bit; CR4.PGE off; a TLB flush through CR3; MTRRdefType saved and written with its enable bit clear; `wbinvd` again.
- **`cache_enable`:** a TLB flush (no `wbinvd`, "they are disabled"); MTRRdefType put back; CR0.CD off; CR4 put back.
- **Only what differs is written** (`set_mtrr_state`): each fixed MSR, each base and each mask compared first, a base or mask without its reserved bits (above the CPU's physical address width). Each kind that differed sets a bit of `smp_changes_mask`: fixed, variable, default type. A write that faults logs `MTRR: CPU 2: Writing MSR 200 to 6:0 failed`.
- **After every core** (`mtrr_state_warn`), once per kind: `mtrr: your CPUs had inconsistent fixed MTRR settings`, `... variable MTRR settings`, `... MTRRdefType settings` (warnings), then `mtrr: probably your BIOS does not setup all CPUs.` and `mtrr: corrected configuration.` (info).
- **When:** at boot every core waits, then one `stop_machine` runs the copy on all at once after the last is online (`cache_aps_init` from `native_smp_cpus_done`). A core onlined later copies alone: `stop_machine_from_inactive_cpu` holds the others, which skip the copy (`cache_ap_online`). Resume does the boot's batch. The global lock `cache_disable_lock` guards its statics (`saved_cr4`, `deftype_lo`).
- **Settings:** `mtrr=debug` prints the state (`print_mtrr_state`).

## Others [read]

| | Copies | When | Sequence |
|---|---|---|---|
| Limine | the boot core's MSRs, raw | each core in its trampoline, before it says it booted | CD on, `wbinvd`, TLB, enable bit off, write all, put MTRRdefType back, TLB, `wbinvd`, CR0 back |
| FreeBSD | its range list and MTRRdefType | each core alone, `init_secondary_tail` ("match the BSP") | PGE off, CD on, `wbinvd`, TLB, enable off, write all, `wbinvd`, TLB, enable, CR0 and CR4 back |
| OpenBSD | the same | each core alone, `mrinit_cpu` | PGE off, `wbinvd`, CD on, enable off, write, enable, CD off, CR4 back |
| Haiku | nothing | each core keeps firmware's; with PAT the MTRRs are "completely ignored" | |

Later changes (Linux's `mtrr_add`, FreeBSD's `x86_mrstore`, OpenBSD's IPI) run on every core at once; at a core's start only that core writes [read].

## The plan [inf]

- **Each core on arrival, alone,** as Linux's hotplug path, FreeBSD and Limine: the others are not changing theirs, so no rendezvous is needed; Linux's boot batch only saves its `stop_machine` once per core. Earlier than Linux's boot, too: before the core writes shared memory, not after every core runs.
- **Linux's sequence and checks:** its `cache_disable`/`cache_enable`, its compare-then-write with reserved bits masked, its change mask, AMD's SYSCFG bit, its lines; no global lock, as the saved CR4 and MTRRdefType are the core's own locals.
- **Pure and tested:** reading the state and applying it through MSR callbacks, so tests give simulated cores.
- **Cost** grows with the cores, once each at start: about 30 MSR reads, 2 `wbinvd`. Nothing at idle.
