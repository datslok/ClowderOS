# Page-table isolation

Covers: `src/mm/pti.c`, `src/mm/pti.h`, `src/mm/entry_area.c`, `src/mm/entry_area.h`, `src/init/isolation.c`, `src/init/isolation.h`, `tests/pti_test.c`

On a CPU with Meltdown a program can read whatever its page tables map, the kernel included. So each program gets a second top-level table without the kernel, but for the doorway the CPU needs to get in. Why, what Linux does and the stages: `docs/research/KPTI.md`.

**Today the second table is built and kept in step, not loaded:** programs still run on the kernel's. The switch is the next stage, so nothing is protected yet.

## When

- **`ptiCpuHasMeltdown`,** Linux's list: every CPU but AMD's and Hygon's, five early Intel Atoms that do not speculate, and those whose `IA32_ARCH_CAPABILITIES` says `RDCL_NO`.
- **`pti=auto`** (the default) isolates there; `pti=on` everywhere; `pti=off` and `nopti` nowhere. Linux's line is logged when the setting goes against the CPU's need.
- **Elsewhere nothing below exists:** one null check where a user table is walked to or freed, and a page a core for its tables.

## The pair

- **A space's top-level table is two pages,** 8 KiB-aligned as Linux's: the kernel's, then the user's. `PageTableMemory`'s `allocatePair` makes it; only address spaces' tables have one (`spaceTables` in `struct KernelMemory`).
- **User half:** an entry put in the kernel's goes in the user's too, so both share every table below and a page is mapped once. Any walk that finds the user's missing stores it, not only the one that made the table: a program on another core would otherwise fault until that one got to it. A table taken away leaves both before it is freed.
- **Kernel half:** the user's copies `userRoot`, the doorway's table, instead of the kernel's.

## The doorway

| What | Where | Rights |
|---|---|---|
| The entry code (`.entry.text`: the stubs, the NMI's and the `syscall` entry) | Its own address, two whole pages (`kernel.ld`) | Run |
| A core's `coreTables` (GDT and TSS, a page of their own) | Its own address, which the `syscall` entry reaches through GS | Write |
| The IDT | The entry area's first page | Read |
| A core's entry stack, its tables again, its four IST stacks | The core's part of the entry area, 15 pages | Stacks write, tables read |

- **The entry area** is a top-level slot of its own (`ffffff0000000000`, 512 GiB), as Linux's `cpu_entry_area`. The kernel's table and `userRoot` share the slot's entry, so what is mapped there later shows in every program's table.
- **Second mappings** of pages the kernel keeps elsewhere: once the GDT and IDT are loaded from here, `sgdt` and `sidt` tell a program nothing of where the kernel's memory is.
- **Guard pages:** an unmapped page lies below the entry stack and each IST stack.
- **Random places:** each core draws within its own share of the slot, so no two meet. With `nokaslr`, in order.
- **Made** with a core's IST stacks (`exceptionsMakeStacks`), before the first address space, as `userRoot`'s top-level entries must not change after.

**Cost, where isolating:** 4 KiB more a program; a core's entry stack and the few tables that map its area.

## Tests

- **`tests/pti_test.c`:** the CPUs, the settings and their lines; the pair kept in step, filled by a later walk, cleared by a release, freed whole; a single table's neighbour left alone; each page of an area, its rights and guards, in both tables; random places; a failure leaving nothing mapped.
- **Each isolating boot** counts every kernel page a new space's user table maps (`isolationCheck`): the doorway's and not one more, or it panics.
- **Boot tests:** `boot-elf-norandmaps-test` runs the Linux programs with `pti=on` on two cores; `boot-mce-intel-test`, on a Skylake, isolates by itself; `boot-test`, on QEMU's AMD CPU, must not.
