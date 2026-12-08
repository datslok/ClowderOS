# Page-table isolation

Covers: `src/mm/pti.c`, `src/mm/pti.h`, `src/mm/entry_area.c`, `src/mm/entry_area.h`, `src/init/isolation.c`, `src/init/isolation.h`, `src/arch/entry_isolated.S`, `tests/pti_test.c`

On a CPU with Meltdown a program can read whatever its page tables map, the kernel included. So each program gets a second top-level table without the kernel, but for the doorway the CPU needs to get in. Why, what Linux does and the stages: `docs/research/KPTI.md`.

**A program runs on its second table,** the kernel on the first; every way in and out switches. With PCID a switch keeps the TLB (`pcid.md`); without, it empties it of all but global pages.

## When

- **A CPU with Meltdown** (`cpuFlaws`, `speculation.md`), Linux's list: every CPU but AMD's and Hygon's, five early Intel Atoms that do not speculate, and those whose `IA32_ARCH_CAPABILITIES` says `RDCL_NO`.
- **`pti=auto`** (the default) isolates there; `pti=on` everywhere; `pti=off` and `nopti` nowhere; `mitigations=off` makes auto off. Linux's line is logged when the setting goes against the CPU's need.
- **Decided before the kernel's own tables are built** (`isolationDecide`), as they then have no global pages.
- **Elsewhere nothing below exists:** one null check where a user table is walked to or freed, one at each thread switch, and a page a core for its tables.

## The pair

- **A space's top-level table is two pages,** 8 KiB-aligned as Linux's: the kernel's, then the user's. `PageTableMemory`'s `allocatePair` makes it; only address spaces' tables have one (`spaceTables` in `struct KernelMemory`).
- **User half:** an entry put in the kernel's goes in the user's too, so both share every table below and a page is mapped once. Any walk that finds the user's missing stores it, not only the one that made the table: a program on another core would otherwise fault until that one got to it. A table taken away leaves both before it is freed.
- **Kernel half:** the user's copies `userRoot`, the doorway's table, instead of the kernel's.
- **The safety net,** Linux's: in the kernel's table the user half's top-level entries are no-execute. A way out that forgot the switch stops the program at its first instruction, instead of running it unprotected unnoticed.

## The switch

Bit 12 of CR3 picks the pair's second page. On the way in the bit is cleared, with bit 11, the program's PCID; on the way out the value comes ready from the core's `pcidCore` (`pcid.md`).

- **The entries are assembled twice** (`src/arch/entry_isolated.S`): the same files with the switches' macros filled in (`src/arch/asm.h`). The boot points the interrupt table and the `syscall` MSR at one set. Linux has one set and patches it at boot.
- **`syscall`:** the user's stack pointer goes to the TSS's unused RSP2, as Linux's, then the switch, then the thread's stack.
- **An interrupt or fault from a program** lands on the core's entry stack (RSP0, the same for every thread); after the switch its frame is copied to the thread's stack.
- **#DB, #DF, #MC and an NMI from the kernel** may come halfway through an entry, with either table loaded: CR3 is kept in R14, the kernel's loaded if the program's was, and put back after. These two writes always flush: rare, and right whatever is owed.
- **On the way out** what is still to be loaded goes to the entry stack, then the switch, `swapgs`, and `sysret` or `iret`.
- **The kernel's own top-level table** lies at a multiple of 8 KiB, as Linux's: with bit 12 set it would be taken for a program's.
- **No kernel page is global,** as its TLB entry would outlive the switch: `PageTableMemory`'s `dropped` leaves the bit out wherever it is asked for.
- **A fault that says nothing:** a program's fault on a kernel address is logged as a protection fault, mapped or not (Linux's `sanitize_error_code`).

## The doorway

| What | Where | Rights |
|---|---|---|
| The entry code (`.entry.text`: the stubs, the NMI's and the `syscall` entry) | Its own address, two whole pages (`kernel.ld`) | Run |
| A core's `coreTables` (GDT and TSS, a page of their own) | Its own address, which the `syscall` entry reaches through GS | Write |
| The IDT | The entry area's first page | Read |
| A core's entry stack, its tables again, its four IST stacks | The core's part of the entry area, 15 pages | Stacks write, tables read |

- **The entry area** is a top-level slot of its own (`ffffff0000000000`, 512 GiB), as Linux's `cpu_entry_area`. The kernel's table and `userRoot` share the slot's entry, so what is mapped there later shows in every program's table.
- **Second mappings** of pages the kernel keeps elsewhere, the GDT, TSS and IDT loaded from here: `sgdt` and `sidt` tell a program nothing of where the kernel's memory is.
- **Its pages are global,** the same in both tables. What keeps its own address is not: the kernel's table may hold it in a huge page, and a TLB holding two page sizes for one address can raise a machine check.
- **Guard pages:** an unmapped page lies below the entry stack and each IST stack.
- **Random places:** each core draws within its own share of the slot, so no two meet. With `nokaslr`, in order.
- **Made** with a core's IST stacks (`exceptionsMakeStacks`), before the first address space, as `userRoot`'s top-level entries must not change after.

**Cost, where isolating:** 4 KiB more a program; a core's entry stack and the few tables that map its area.

## Tests

- **`tests/pti_test.c`:** the settings and their lines; the pair kept in step, its no-execute side, filled by a later walk, cleared by a release, freed whole; a single table's neighbour left alone; the global bit left out; each page of an area, its rights and guards, in both tables; random places; a failure leaving nothing mapped.
- **Each isolating boot** counts every kernel page a new space's user table maps (`isolationCheck`): the doorway's and not one more, and a page from each of the kernel's mappers must not be global, or it panics.
- **`boot-user-pti-test`:** calls, faults, preemption, and NMIs sent at a program making calls until 5 have come at the `syscall` entry's first instruction and 5 after the exit's switch, the kernel's code on the program's table.
- **`boot-entry-debug-pti-test`:** a hardware breakpoint on the `syscall` entry's first instruction, so a #DB comes with the program's table loaded; it must be reported as any kernel fault. `boot-entry-debug-test` is the same without isolation.
- **Others:** `boot-elf-norandmaps-test` runs the Linux programs with `pti=on` on two cores; `boot-mce-intel-test`, on a Skylake, isolates by itself; `boot-test`, on QEMU's AMD CPU, must not.
