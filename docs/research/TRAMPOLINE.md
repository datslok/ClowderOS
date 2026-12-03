# Our own trampoline: the kernel starts its cores

Until now Limine starts every core and parks it in its own memory; the kernel moves each one off and releases it (`SMP.md`). Starting them ourselves, with INIT and two STARTUP messages to a page below 1 MiB, is what bringing a core back online, waking from sleep and our own loader all need. From Linux, FreeBSD, OpenBSD, Managarm, Haiku, Asterinas and Limine. Written Dec 3, 2026, before the code.

Tags: **[read]** is stated in a source, **[inf]** is our inference, **[unverified]** was recalled, second-hand or from a search snippet.

## Sources

- Linux (torvalds/linux master d06ce6f1eb5e, Dec 3 2026): `arch/x86/realmode/init.c`, `realmode/rm/trampoline_64.S`, `trampoline_common.S`, `header.S`, `wakeup_asm.S`; `arch/x86/include/asm/realmode.h`, `smp.h`; `arch/x86/kernel/head_64.S`, `smpboot.c`, `setup.c`, `x86_init.c`, `apic/apic.c`, `acpi/sleep.c`, `acpi/madt_wakeup.c`, `cpu/mce/core.c`, `cpu/mce/intel.c`; `arch/x86/mm/kaslr.c`; `kernel/cpu.c`, `kernel/power/suspend.c`.
- FreeBSD (main 47f4884c, Dec 3): `sys/amd64/amd64/mpboot.S`, `mp_machdep.c`, `sys/x86/x86/mp_x86.c`, `local_apic.c`, `sys/amd64/acpica/acpi_wakeup.c`. OpenBSD (master 928113c8): `sys/arch/amd64/amd64/mptramp.S`, `cpu.c`, `lapic.c`, `acpi_machdep.c`.
- Managarm (master 9fcc88d1): `kernel/thor/arch/x86/trampoline.S`, `cpu.cpp`. Haiku (master 696deadf): `src/system/boot/platform/efi/arch/x86/arch_smp.cpp`, `long_smp_trampoline.S`. Asterinas (main 141dcb21): `ostd/src/arch/x86/boot/ap_boot.S`, `smp.rs`.
- Limine (v12.x 7166c860): `common/sys/smp.c`, `smp_trampoline.asm_x86`, `common/mm/pmm.s2.c`; limine-protocol trunk 877c2d4c, `PROTOCOL.md`.
- Intel SDM vol. 3A, MP initialization ("Typical AP Initialization Sequence") and AMD APM vol. 2 ch. 16: not read this time, so their numbers below are [unverified].

## Waking a core [read]

A core asleep after power-on or INIT waits for a STARTUP IPI (SIPI). Its 8-bit vector names a 4 KiB page below 1 MiB; the core starts there in real mode at CS = vector << 8, IP = 0.

| | Who wakes | Order | After INIT | SIPIs | Waits for the core |
|---|---|---|---|---|---|
| Linux | kernel | parallel | 0 on modern CPUs, else 10 ms | 2, each 10 µs + 10 µs (legacy 300 + 200) | 10 s |
| FreeBSD | kernel | serial | 10 ms | 2, 200 µs each | 5 s, then panics |
| OpenBSD | kernel | serial | 10 ms, then 10 ms more | 2, 200 µs each | 1 s, 20 s, 1 s by stage |
| Managarm | kernel | serial | 10 ms | 2, 200 µs each | for ever |
| Haiku | its EFI loader | serial | 10 ms | 2, 200 µs each | for ever, polled each 1 ms |
| Asterinas | kernel | broadcast | 100M TSC cycles | 2, 20M cycles each | for ever |
| Limine | loader | serial, MADT order | 10 ms, no de-assert | 2, 200 µs | 1 s (100 × 10 ms), then skips it |

- **Linux's delays** (`smpboot.c`): `init_udelay` is 0 for Intel from the Pentium Pro, AMD from family 0xF, Hygon from 0x18; else 10 ms (`UDELAY_10MS_LEGACY`), settable with `cpu_init_udelay=`. The comment: the MP spec 1.4 (1997) example's 10 ms "slows boot and resume on modern processors". So a modern core costs INIT, de-assert, SIPI, 20 µs, SIPI, 20 µs.
- **Linux's sequence** (`send_init_sequence`, `wakeup_secondary_cpu_via_init`): clear the ESR when `maxlvt > 3` (Pentium erratum 3AP); INIT level-assert, wait for the ICR, `udelay(init_udelay)`; INIT de-assert, wait. Two SIPIs only for an integrated APIC (an 82489DX gets none); each: clear ESR, ICR = `DM_STARTUP | page`, 10 µs, wait for the ICR, 10 µs, `accept = ESR & 0xEF`; any error stops. Messages `APIC never delivered???`, `APIC delivery error (%lx)`, `do_boot_cpu failed(%d) to wakeup CPU#%u`.
- **The ICR:** xAPIC writes ICR2 (destination << 24) then ICR, polling the busy bit up to 100 ms; x2APIC is one 64-bit MSR write (0x830), destination in bits 63:32, no busy bit (Linux, FreeBSD, Haiku skip the wait). OpenBSD fences (`mfence; lfence`) before an x2APIC ICR write so the core sees earlier stores.
- **The second SIPI:** FreeBSD's comment says only one SIPI is recognised after INIT unless INIT was latched (the P5 bug). Managarm makes the core wait in real mode until both are sent, so a core woken by the first cannot run twice; Linux's needs no such wait, as nothing per core changes before the core reports in.
- **Warm reset** (CMOS 0x0F = 0x0A, the 40:67 vector): legacy BIOS only; Linux gates it on `x86_platform.legacy.warm_reset`, FreeBSD skips 40:67 on EFI.
- **Confidential VMs:** SEV-ES/SNP and TDX guests cannot use INIT-SIPI; TDX firmware publishes ACPI's multiprocessor wakeup mailbox (MADT type 0x10), entered in 64-bit mode. Only TDX guests have it [inf]; it can sit behind the same "wake a core" interface later.

## The trampoline page [read]

- **Linux** takes one page-aligned blob (trampoline, S3 wakeup, reboot stub) from memblock below 1 MiB (`reserve_real_mode`), then reserves the whole first 1 MiB. It copies the blob there and fixes it up by a relocation table (16-bit segments, 32-bit linear addresses). Later the text is made RX, rodata RO and NX, data RW and NX.
- **FreeBSD** allocates a page below 1 MiB for each `start_all_aps` and frees it after; the core fixes its own far jumps from `%cs << 4`. **Limine** takes the first free page from 0x1000 up, once. **OpenBSD** uses fixed pages 0x10000 and 0x11000, Managarm 0x10000, Haiku 0x8000 and 0x9000, Asterinas 0x8000 (linked to run there).
- **Linux's header:** `start` (the kernel's virtual entry), `efer` (the boot core's, LMA cleared: "Some AMD processors will #GP(0) if EFER.LMA is set in WRMSR"), `cr4` (the boot core's, PCIDE cleared, set later), flags, a lock word.
- **Linux's page table** (`trampoline_pgd`, in the low blob, so below 4 GiB as a 32-bit CR3 needs): slot 0 maps low memory 1:1 (the direct map's first slot, or with KASLR a fresh PUD for the first 1 GiB); the kernel half is copied from `init_top_pgt`. FreeBSD instead adds a temporary 1:1 map of the low 4 GiB to the kernel's own tables and removes it after.

## The climb [read]

- **Linux (`trampoline_64.S`):** `cli; wbinvd`; CS:IP normalised; takes `tr_lock` for the one shared real-mode stack; `verify_cpu` (halts on failure). A zero IDT (any fault shuts the core down), its own GDT (32-bit code, 64-bit code, data), CR0.PE; in 32-bit mode: segments, CR4 from the header (PAE, and LA57 if the boot core has it), CR3 the trampoline table, EFER written only if it differs (LME, NX, SCE), CR0.PG; a far jump to 64-bit code, then `jmp *tr_start` into the kernel.
- **In the kernel (`head_64.S`):** CR3 = the kernel's table (dropping the 1:1 map); CR4 keeps PAE, LA57, MCE; PSE, then PGE turned on in a second write, which flushes global entries. With parallel start (`STARTUP_READ_APICID`) the core reads its APIC ID (the x2APIC MSR, forcing x2APIC on if the kernel uses it, else the xAPIC page) and searches `cpuid_to_apicid[]`; not found, it frees the lock and halts. Then its stack, frees `tr_lock`, loads its GDT, GS base, EFER.SCE and NX, CR0.
- **Others:** Managarm and Haiku turn on SSE in the trampoline; Managarm clears CR0.CD and NW ("APs boot with CR0.CD=1, NW=1"); Limine sets PAT, copies the APIC base and syncs MTRRs.
- **Limine loads a 32-bit TSS before paging:** "Intel faults IA-32e activation with a 16-bit TSS in TR" (it cites SDM 325462-092 12.8.5); AMD needs a branch right after CR0.PG. Linux does neither and boots on both [inf: the TSS fault needs a task switch or a later check that Linux never reaches].
- **Identity:** Linux and OpenBSD search by APIC ID; FreeBSD, Haiku and Managarm patch one core's data and start cores one at a time; Asterinas counts arrivals with `lock xadd`.

## Starting all cores [read]

- **Linux in parallel** (`cpuhp.parallel=`, on by default since 6.5): every primary thread is sent INIT-SIPI-SIPI, then waited for; then their SMT siblings, which must not run while a primary thread loads microcode. Each waits in `cpuhp_ap_sync_alive` (10 s timeout, `CPU%u failed to report alive state`).
- **Limine without the MP request** never touches the other cores: "This will not be done if this request is not present" [read]. They stay where firmware left them, on UEFI its own halt loop [unverified], which INIT ends.

## Offline, online, sleep [read]

- **Linux takes a core offline:** interrupts moved off it (`fixup_irqs`), its APIC soft-disabled (it "still responds normally to INIT, NMI, SMI, and SIPI"), then `mwait_play_dead` (or `hlt` after `wbinvd`). Online again is a full INIT-SIPI-SIPI through the same trampoline; x86 has no other way back.
- **CMCI:** going down, the core gives up its banks (`cmci_clear`); once it is dead, the others claim them (`cmci_rediscover`); both skipped during suspend.
- **Kexec:** cores in `mwait_play_dead` are told to `hlt` instead (control word `0x4A17DEAD`), as the new kernel may overwrite their monitored line.
- **S3:** the boot core wakes through `wakeup_asm.S`, which ends in the same `trampoline_start`; the others are taken offline before sleep and brought back after as hot-plug, so again by INIT-SIPI-SIPI. FreeBSD and OpenBSD also redo INIT-SIPI-SIPI on resume; FreeBSD never brings an offline core back.

## The plan

- **Our trampoline starts every core at boot** (the user's go, Dec 3, 2026): Limine's MP request is dropped. One path for boot, online and resume, tested every boot; the loader no longer holds our cores, so the move off its memory goes; Limine's 10 ms or more a core, one at a time, becomes tens of µs for all, as Linux's.
- **Its pages:** a code page and a data page below 1 MiB from usable memory (the buddy never hands that range out), kept for the kernel's life. The code is copied once and is then read-only; the data page is never executable.
- **Its page table**, below 4 GiB for the 32-bit CR3: slot 0 a 1:1 map of only those two pages (code RX, data read-only and NX), not the direct map's slot, so no writable alias is ever executable; the kernel's half copied from the kernel's table each time cores are woken.
- **The climb as Linux's,** with no stack: the boot core already checked the CPU's features, so no `verify_cpu`, no real-mode stack and no lock: every core climbs at once. Absolute addresses come from `%cs << 4`, as FreeBSD's, so the code needs no relocation table. In the kernel, the core reads its APIC ID, finds its start record, and loads its own stack, GDT, TSS, IDT and GS, as today's waiting room does.
- **The sender as Linux's:** ESR cleared, INIT assert and de-assert, `init_udelay` by Linux's vendor rule and `cpu_init_udelay=`, two SIPIs each 10 µs + 10 µs (300 + 200 on old CPUs), ESR checked, Linux's messages. Primary threads in parallel, then siblings, as Linux's (we load no microcode yet, but the order costs nothing and will be needed). Each wait through the clock, Linux's 10 s.
- **The cores from the MADT,** with Limine's skip rules (APIC ID 0xff, not enabled, an xAPIC entry duplicated by an x2APIC one, duplicates), counted before memory's sizes, as Linux reads the MADT in `setup_arch`.
- **Woken before firmware's memory is reclaimed** [inf]: a firmware that parks cores in memory the map calls usable would otherwise run them in pages the buddy hands out.
- **Later, on the roadmap:** cores offline and back online (phase 5, with `/sys`), sleep (phase 16), our own loader (phase 16); the ACPI mailbox only for confidential VMs.
- **Cost grows with** the cores: two IPIs and about 40 µs each, all in parallel; three low pages and the table pages, once; idle nothing.
