# Page-table isolation against Meltdown (KPTI)

Why a program must not have the kernel in its page tables on some CPUs, what Linux does, and our design (the user's go, Dec 8, 2026). Stages 1 and 2 are built: `docs/architecture/pti.md`.

Read: Linux v6.12's `Documentation/arch/x86/pti.rst`, `arch/x86/mm/pti.c`, `arch/x86/entry/calling.h`, `arch/x86/entry/entry_64.S`, `arch/x86/include/asm/cpu_entry_area.h`, `arch/x86/kernel/cpu/common.c`; QEMU's `target/i386/cpu.c` (master, Dec 8, 2026). Marks: [read] read there, [inf] our own reasoning.

## The problem

A CPU with Meltdown reads a kernel page from user mode for a moment before refusing it, and the program can work out what was read. What is not in the page tables cannot be read so.

## What Linux does [read]

- **Two top-level tables a process,** 8 KiB together: bit 12 of CR3 picks the user's. A user-half entry is written to both, so every lower table is shared.
- **The user's table holds the kernel's entry code and each core's `cpu_entry_area`:** the GDT, the entry (trampoline) stack, the TSS (read-only), the IST stacks with guard pages. Also the per-CPU TSS, which the `syscall` entry uses as scratch.
- **No-execute on the user half of the kernel's table:** a missed switch crashes the program at its first instruction.
- **The switches:** to the kernel's on every entry from user mode, before its stack is touched; back on the trampoline stack, last. An entry that may come from anywhere (NMI, #DB, #MC) saves CR3, switches only if the user's was loaded, and puts it back.
- **Kernel pages are not global,** else their TLB entries would outlive the switch. Without PCID, `pti=auto` keeps the kernel's code global and in both tables.
- **Which CPUs:** all but a list (every AMD and Hygon family, some others) and those whose `ARCH_CAPABILITIES` MSR says `RDCL_NO`. Settings: `pti=on`, `off`, `auto`; `nopti`.
- **PCID:** two numbers a space, kernel's and user's, so a CR3 write keeps the TLB. A user-side flush waits for the way back (`user_pcid_flush_mask`). Without PCID every call and interrupt empties the TLB.
- **Cost:** a CR3 write is about a hundred cycles, at every entry and exit.

## The design [inf]

- **Linux's two tables,** the shared lower levels and the no-execute safety net.
- **The doorway** a core: the GDT, the TSS, an entry stack, the IST stacks; for all, the IDT and the entry code in a section of its own. The flags the entries read (`entryClac`, `entryIstGs`) must be mapped too, or read only after the switch.
- **The entries assembled twice,** with and without the switch, the MSRs and gates pointed at one set at boot. CPUs without the flaw (the Zen 4 target) pay nothing, and no branch can be mispredicted past the switch. Linux patches its code at boot instead.
- **PCID in the same step:** without it each call would empty the TLB. It is now in another roadmap line, with the slab caches.

- **The `syscall` entry's one word before the switch** is the TSS's unused RSP2, as Linux's, in the core's page of tables, reached through GS. `syscallStackTop` is read after it. The entry without the switch keeps `syscallUserStack`, beside `syscallStackTop` in one cache line.

## The stages

- **The second table** (built): the CPU check and the settings, the doorway, the user's table kept in step; unit tests, not used yet.
- **The switch** (built): every entry and exit, the NMI's and the IST's too; kernel pages not global; the program boot tests also with `pti=on`. The GDT, IDT, TSS and IST stacks then used through the entry area, and the no-execute safety net: before the switch it would stop every program, as they run on the kernel's table.
- **PCID:** the flushes by number, the user's side put off to the way back. Then also measured on the laptop: the entry code as global pages, as Linux has it, which needs it in 4 KiB pages in the kernel's table too.

## Testing

- **QEMU's TCG runs the switch but not PCID** (missing from `TCG_EXT_FEATURES`) [read]. That stage needs unit tests, and the test laptop or another emulator; whether Bochs does it is unchecked.
- **Meltdown itself** shows only on an affected CPU. Offered: a small test on the laptop against our own kernel, reading a planted secret with `pti=off` and failing with the fix on.
