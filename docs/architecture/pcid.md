# PCID

Covers: `src/arch/pcid.c`, `src/arch/pcid.h`, `tests/pcid_test.c`, `tests/programs/call_cost.c`

The TLB is the CPU's small memory of which page an address leads to. Without PCID, loading another page table throws it away. With it, each entry carries the number in CR3's low 12 bits, the CPU uses only the loaded number's entries, and a switch can keep the rest. That helps twice: between programs, on every CPU that has it (the Zen 4 target too), and at every system call under page-table isolation (`pti.md`). The scheme is Linux's.

## The slots

- **Six a core** (`PCID_SLOTS`, Linux's `TLB_NR_DYN_ASIDS`), for the last spaces it ran, taken over in turn. No core asks another, and numbers never run out.
- **A slot's number** is its index plus 1; 0 is the boot's. With isolation the program's table has that plus 2048: one bit.
- **A space's `id`** (Linux's `ctx_id`) is never used again, so a new space at an old one's address never gets its entries.
- **The kernel's own tables** take a slot as a space would, under `PCID_KERNEL_TABLES` (Linux's `init_mm`), loaded when a core is sent off a space at its end (`address-spaces.md`). Not 0, an unused slot's: a slot taken over for them would then keep its old space's entries.
- **Each slot notes the space's `tlbGeneration`** its entries follow. `pcidLoad` keeps them only if nothing changed since.
- **Without PCID** the same code uses one slot and flushes at every load of another space.

## What a flush reaches

| Change | This core | Later |
|---|---|---|
| Up to 33 pages of the loaded space | `invlpg`; the program's number by INVPCID | Without INVPCID the program's number is flushed whole on the way out |
| More, or one change missed before | The space's number, by a CR3 write | The program's number on the way out |
| A space not loaded | Nothing | Its generation, at the next load |
| A kernel page, global | `invlpg`, which reaches every number | Nothing |
| A kernel page under isolation, not global | `invlpg` | The core's other slots are forgotten at the next load |
| More than 33 kernel pages, or a kernel table freed | Everything, every number | Nothing |

- **The generation is raised before the flush,** as Linux's `inc_mm_tlb_gen`. A thread moved to another core in between is flushed there as its space is loaded.
- **A flush done here is noted in the slot,** so a program's own `munmap` costs no second flush when it comes back.
- **A freed kernel table** needs more than Linux's one `invlpg`: that drops the cached pointers to tables of the loaded number only.

## The entries

The isolated entries run the same instructions with PCID and without; only the words they read differ. So QEMU's software CPU, which has no PCID, tests every one.

- **In:** CR3's bits 11 and 12 cleared, then the word in the TSS's unused RSP1 added: bit 63, which keeps the TLB, or 0 without PCID.
- **Out:** `userTable` of the core's `pcidCore`, with `userFlush` taking bit 63 off it, once, when a flush is owed. Linux reads CR3, looks its number up in a mask and branches.

## When

`tlbPcidFor` decides, as Linux's `setup_pcid`: off with `nopcid`, without global pages, and on Alder Lake and Raptor Lake until the microcode that fixes `invlpg` for global pages. `noinvpcid` leaves INVPCID unused. Where they are on, the boot's `page tables: switched` line names them.

**Cost:** six compares and a CR3 write when a core changes space; three instructions on memory at each isolated exit, one at each entry; 184 bytes a core. Idle, nothing.

## Tests

- **`tests/pcid_test.c`** runs the code on a pretend CPU whose TLB keeps every entry until it is flushed, so a forgotten flush reads an old value. 20,000 random steps (programs switched, ended and replaced, pages changed here and elsewhere) on each of the 8 kinds of CPU; then what each case may cost.
- **`tests/tlb_test.c`:** the settings, the Intel models and their microcode.
- **`test-spaces`** (`boot-threads-test`): a page replaced while CPU 1 runs another space is read anew.
- **`call_cost`,** run with the other Linux programs by `test-elf`, times a system call alone and with 48 pages read after it. Its numbers mean something only on a real machine.
- **Not yet run on a CPU with PCID:** `ROADMAP.md`.
