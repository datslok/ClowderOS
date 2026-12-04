# The local APIC, x2APIC, the IOAPIC and the old PICs

How each core's interrupt controller (the local APIC, in x2APIC mode where it can be) and the chip routing device lines to cores (the IOAPIC) are brought up, and how the two old 8259 PICs are silenced. From Linux, FreeBSD, Managarm, Haiku, Asterinas, SerenityOS and QEMU's own models. Written Dec 2, 2026, before the code. The clock and the timers: `TIME.md`.

Tags: **[read]** is stated in a source, **[inf]** is our inference, **[unverified]** was recalled, second-hand or from a search snippet.

## Sources

- Linux (torvalds/linux master, 693c2e04, Nov 13 2026): `arch/x86/kernel/apic/apic.c`, `io_apic.c`, `vector.c`, `x2apic_phys.c`, `x2apic_cluster.c`, `apic_flat_64.c`, `init.c`, `probe_64.c`; `arch/x86/include/asm/apicdef.h`, `apic.h`, `io_apic.h`, `irq_vectors.h`, `msr-index.h`, `processor.h`, `pc-conf-reg.h`; `arch/x86/kernel/i8259.c`, `mpparse.c`, `x86_init.c`, `kvm.c`, `acpi/boot.c`, `time.c`, `i8253.c`; `kernel/irq/matrix.c`; `drivers/iommu/intel/irq_remapping.c`; KVM's `arch/x86/kvm/lapic.c` as an executable reading of the SDM's x2APIC rules.
- FreeBSD (main, 0307bad8, Dec 1 2026): `sys/x86/x86/local_apic.c`, `io_apic.c`, `intr_machdep.c`; `sys/x86/acpica/madt.c`; `sys/x86/include/apicreg.h`, `apicvar.h`.
- Managarm (master, 716859f4): `kernel/thor/arch/x86/pic.cpp`, `thor-internal/arch/pic.hpp`. Haiku (master): `src/system/kernel/arch/x86/apic.cpp`, `ioapic.cpp`. Asterinas (main, ae467c49): `ostd/src/arch/x86/kernel/apic/`. SerenityOS (master): `Kernel/Arch/x86_64/Interrupts/IOAPIC.cpp`, `InterruptManagement.cpp`.
- QEMU (master, 11.1.92): `target/i386/cpu.c`, `hw/intc/apic.c`, `apic_common.c`, `ioapic.c`, `hw/i386/acpi-build.c`, `acpi-common.c`, `x86-common.c`.
- Intel SDM vol. 3 (the APIC chapter) was not read as a PDF: its rules here come from felixcloutier.com's WRMSR page [read] and the kernels and emulators that implement them. Intel's 82093AA datasheet was not read; four kernels' headers and QEMU's model agree on its layout.

## The local APIC

- **Two ways in:** xAPIC, a 4 KiB page of registers at the address in `IA32_APIC_BASE` (MSR 0x1b, default 0xfee00000); x2APIC, the same registers as MSRs `0x800 + offset / 16`, with 32-bit APIC IDs [read].
- **Detection:** CPUID.1:ECX bit 21 [read]. **Switching on:** `IA32_APIC_BASE` bit 11 enables, bit 10 is x2APIC. Disabled to x2APIC and x2APIC to xAPIC are illegal and fault (#GP in QEMU and KVM); from xAPIC one write may set both bits [read].
- **What differs in x2APIC** [read, KVM, QEMU, Linux]: ICR is one 64-bit MSR (0x830, destination in bits 63:32), no ICR2; DFR does not exist; LDR (0x80d) is read-only; writing anything but 0 to ESR (0x828) faults; SELF_IPI (0x83f) is new. EOI is a write of 0 to 0x80b.
- **Not serializing:** writes to MSRs 0x802-0x83f and to `IA32_TSC_DEADLINE` are not, unlike most WRMSRs [read, SDM via felixcloutier]. Linux puts `mfence; lfence` before an IPI that publishes data, never before an EOI, and drops the fence on AMD ("AMD CPUs don't need fencing") [read]. FreeBSD fences every x2APIC write but the EOI [read].

### Who turns x2APIC on

| | Policy |
|---|---|
| Linux | Bare metal: only with the IOMMU's interrupt remapping in x2APIC mode, else "x2apic: IRQ remapping doesn't support X2APIC mode" and xAPIC; in a guest when the hypervisor allows it |
| FreeBSD | Whenever the CPU has it, unless DMAR's opt-out flag, VMware without redirection, or a Sandy Bridge from three makers with a BIOS bug; keeps a firmware-enabled one |
| Managarm, Asterinas | Whenever the CPU has it |
| Haiku | Under a hypervisor, or when firmware already turned it on |

- **Why Linux insists on remapping:** "Using X2APIC without IR is not architecturally supported on bare metal but may be supported in guests" [read]. The IOAPIC and MSI address only 8-bit destinations, so without remapping Linux caps APIC IDs at 255 and refuses CPUs above [read].
- **Firmware may hand it over on and locked:** if MSR 0x10a bit 21 is set, MSR 0xbd bit 0 says xAPIC is gone; Linux then cannot turn x2APIC off ("APIC locked in x2apic mode, can't disable") [read]. An LKML thread of Feb 2026 describes Intel's plan: firmware locking x2APIC on Arrow and Lunar Lake, xAPIC "removed from the processor entirely" from Nova Lake [read, a developer's description, not Intel's document].
- **Support:** Intel since Nehalem (2008), AMD since Zen 2 (2019) [unverified, Linux patch text]; so Ryzen 1000 and 2000 have only xAPIC [inf]. The 7800X3D lists `x2apic` [unverified, a public lscpu dump]; Kaby Lake has it [unverified].
- **QEMU without KVM:** x2APIC since QEMU 9.0 (Feb 2024 commits) [read; release unverified]. `-cpu max` offers it, `qemu64` does not (`+x2apic` adds it); APIC IDs above 255 need no IOMMU device [read].
- **Security:** no register page means no AEPIC Leak (CVE-2022-21233, stale data from misaligned reads of the xAPIC page; Intel's fix is "enable x2APIC") and nothing to move over SMRAM as in "The Memory Sinkhole" (Black Hat 2015) [read, second-hand summaries]. FreeBSD maps the xAPIC page uncached even in x2APIC mode, for "CPU errata present on all Intel processors" [read].

### Bringing a core's APIC up (Linux's `setup_local_APIC`) [read]

- The SVR's enable bit cleared first, in case kexec left it on.
- **TPR = 0x10:** "accept all except vectors 0-31", as a vector 16-31 would be taken for an exception. FreeBSD and Haiku use 0.
- **Stale in-service bits drained** with EOIs ("APIC: Stale ISR").
- **SVR = 0x1ff:** enabled, spurious vector 0xff (low four bits must be 1 on old CPUs). The spurious vector never gets an EOI: "Spurious APIC interrupt (vector 0xFF) on CPU#%d, should never happen."
- **LINT0** ExtINT, masked; **LINT1** NMI. Linux hard-codes LINT1 and only warns "NMI not connected to LINT 1!" from the MADT; FreeBSD programs the pins the MADT's NMI entries name, with their polarity and trigger.
- **Errors:** LVT error = vector 0xfe; ESR written 0 and read, before and after.
- **Log:** "x2apic enabled", "x2apic: enabled by BIOS, switching to x2apic ops", "Switched APIC routing to: physical x2apic" (or "cluster x2apic", "physical flat").
- Asterinas uses spurious vector 15, inside the exception range, and polls ICR's delivery bit, which x2APIC lacks [read; the bit unverified]: not copied.

### The old 8259 PICs [read]

- The MADT's PCAT_COMPAT flag says they exist; Linux then does not probe them ("Some BIOSes leave the PIC uninitialized").
- Linux remaps them to vectors 0x30-0x3f (so a stray line cannot look like an exception) and masks every line: 0xff to ports 0x21 and 0xa1. Managarm and Haiku also remap, then mask.
- **IMCR** (ports 0x22, 0x23): only for MP-table boards in PIC mode, 32-bit Linux only; x86-64 never touches it.

## The IOAPIC

- **Window:** IOREGSEL at base + 0x00, IOWIN at + 0x10, EOI at + 0x40, 32-bit accesses only, one page mapped uncached [read].
- **Registers:** 0 ID (bits 24-31), 1 version (bits 0-7) and the highest entry (bits 16-23, so pins = it + 1), 2 arbitration; entry n at 0x10 + 2n (low) and 0x11 + 2n (high) [read].
- **Versions:** 0x11 is the 82093AA; 0x2X has the EOI register (PCI 2.2); Linux and FreeBSD gate it on >= 0x20 [read].

| Bits | Field |
|---|---|
| 0-7 | Vector |
| 8-10 | Delivery: 000 fixed, 001 lowest priority, 010 SMI, 100 NMI, 101 INIT, 111 ExtINT |
| 11 | Destination mode: 0 physical, 1 logical |
| 12 | Delivery status (read-only) |
| 13 | Polarity: 0 high, 1 low |
| 14 | Remote IRR (read-only; level only, cleared by an EOI with the same vector) |
| 15 | Trigger: 0 edge, 1 level |
| 16 | Masked |
| 49-55 | APIC ID bits 8-14, only under a hypervisor's extended destination ID (KVM: CPUID 0x40000001 EAX bit 15) |
| 56-63 | Destination APIC ID |

- **Write order:** high word then low to install; low first to mask; read a register back after masking. Managarm: without it "the I/O APIC submits IRQs to the local APIC even *after* they have been masked" [read].
- **One lock** around each select-then-access pair (Linux's `ioapic_lock`, FreeBSD's `icu_lock`, Haiku's per IOAPIC) [read].

### Linux's way [read]

- **Registering one from the MADT:** refused if the address is 0 ("Bogus (zero) I/O APIC address found, skipping!"), already used, all three registers read all ones ("registers return all ones, skipping!"), or its GSI range overlaps an earlier one. Logged: `IOAPIC[%d]: apic_id %d, version %d, address 0x%x, GSI %d-%d`, the version in decimal (0x20 prints 32). On 64-bit (`io_apic_unique_id`), the MADT's ID is kept when free, else the register's when free, else the first free one is written to the chip.
- **At start, `clear_IO_APIC`:** "Do not trust the IO-APIC being empty at bootup". Each pin but those in SMI mode is masked; a stuck remote IRR is cleared (set level, EOI); then a fully masked entry. An unmasked ExtINT pin is remembered for kexec.
- **ISA lines to GSIs:** an identity table, then each MADT override; an override from 16 or above is refused, IRQ 0 is forced to edge ("HUGE increase of timer interrupts"), and a GSI taken by an override is no longer its own ISA line's.
- **Defaults:** ISA edge, active high; the SCI level, active low; PCI and every other GSI level, active low ("PCI interrupts are always active low level triggered").
- **Vectors:** devices from 0x20; ISA lines on CPU 0 at 0x30 + irq at boot; system vectors from the top: 0xff spurious, 0xfe error, 0xfd reschedule, 0xfc and 0xfb call function, ..., 0xec the local timer, 0xeb the first. Each CPU has its own vector bitmap; a new IRQ goes to the CPU with the most free vectors, the lowest free one.
- **Level EOI:** the local APIC's EOI is broadcast to every IOAPIC by vector. If the TMR shows edge for a level line (an 82093AA erratum), Linux also writes the IOAPIC's EOI register. Linux never uses directed EOI; FreeBSD does, except under KVM.
- **The PIT's pin check (`check_timer`)** runs only when the PIT or HPET is the global timer: with the TSC deadline, ARAT and no HPET it never runs.

### The others [read]

| | Vectors | Destination | Level lines |
|---|---|---|---|
| FreeBSD | Per CPU, first free from 0x30 | The boot CPU, then round-robin | Directed EOI when offered |
| Managarm | A vector free on every CPU | CPU 0 | Masked while handled |
| Haiku | GSI + a fixed base | The boot CPU, moved later | LAPIC EOI only |
| SerenityOS | IRQ + 0x50 | CPU 0 | LAPIC EOI only |

- **Managarm's warning:** "the EOI of a level-triggered IRQ is broadcast by vector only, so a vector shared with another level-triggered pin (even one that targets a different CPU) would cause EOI to clear unrelated I/O APIC remote IRRs" [read].
- **Haiku calls `_PIC(1)`** before reading `_PRT`, as firmware answers differently by interrupt model [read].

### What the machines have

- **QEMU q35** [read]: one IOAPIC, ID 0, 0xfec00000, 24 pins, version 0x20. Overrides: IRQ 0 to GSI 2 (conforming); IRQ 5, 9, 10, 11 level, active high. The SCI on GSI 9; PCI on GSI 16-23, level, active high.
- **Kaby Lake laptops:** `IOAPIC[0]: apic_id 2, version 32, address 0xfec00000, GSI 0-119` [unverified, dmesg snippets of Kaby Lake laptops].
- **AM5:** two, version 33: GSI 0-23 at 0xfec00000 and 24-55 at 0xfec01000 [unverified, a Ryzen 7950X dmesg snippet]. GSI bases come from the MADT, never assumed.
- **Who still needs it** [inf]: the ACPI SCI (power button, lid, battery, EC), the PS/2 keyboard and touchpad (IRQ 1, 12) on laptops, COM1 (IRQ 4), PCI INTx where MSI is missing, Intel's I2C touchpad controllers on GSIs above 23 [unverified]. NVMe, xHCI, AHCI and GPUs use MSI-X.

## The plan

What ClowderOS takes, and what its cost grows with.

- **x2APIC whenever the CPU has it (FreeBSD's policy),** unless DMAR's opt-out flag says no; a firmware-enabled or locked one is kept. Linux's demand for interrupt remapping guards CPUs with IDs above 255, which IOAPIC and MSI cannot reach without it; we refuse those CPUs, as Linux does, until the IOMMU step brings remapping.
- **xAPIC kept as the fallback,** behind one register-access layer: Ryzen 1000 and 2000 and DMAR opt-outs need it. Its page mapped uncached through `io_map`, never moved; the base masked to the CPU's physical address width (Managarm's TODO).
- **A core's APIC: Linux's order** (SVR off, TPR 0x10, stale ISR drained, SVR 0x1ff, LVTs masked), with **LINT pins from the MADT's NMI entries** (FreeBSD's way), error vector 0xfe, ESR cleared. The spurious handler returns without an EOI.
- **Linux's vector numbers:** 0xff spurious, 0xfe error, 0xec the timer, devices from 0x20; per-core vector bitmaps, but a level-triggered IOAPIC line takes a vector free on every core (Managarm's point).
- **The 8259s** remapped to 0x30-0x3f and masked when the MADT says they exist.
- **IOAPICs:** registered with Linux's checks and log line, cleared as `clear_IO_APIC`, the ISA table built from the overrides by Linux's rules. One call routes a GSI to a vector on a core with its trigger and polarity; nothing is unmasked until a driver asks. LAPIC EOI, plus the IOAPIC's EOI when the TMR disagrees (Linux's net); no directed EOI yet.
- **Tested in QEMU both ways:** `-cpu qemu64,+x2apic` (the runner's default) and plain `qemu64` for xAPIC. An IOAPIC line proven end to end by COM1's transmit-empty interrupt [inf].
- **Cost:** nothing at idle; an EOI is one WRMSR. Memory: one page for the xAPIC fallback, one a IOAPIC, a 32-byte vector bitmap a core.
