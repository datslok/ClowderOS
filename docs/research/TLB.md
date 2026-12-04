# TLB shootdowns: flushing every core

How a change to the kernel's mappings reaches every core's TLB, and how freed ranges wait for one flush: from Linux, FreeBSD and AMD's manual. Written Dec 4, 2026, before the code; the plan for the roadmap's TLB step. The flush within one core: `docs/research/VMALLOC.md`, "Unmapping, the flush and huge pages".

Tags: **[read]** is stated in a source, **[inf]** is our inference, **[unverified]** was recalled or summarised, not read in the source itself.

## Sources

- Linux (github.com/torvalds/linux, master, read Dec 4, 2026): `arch/x86/mm/tlb.c`, `arch/x86/include/asm/tlb.h`, `arch/x86/include/asm/cpufeatures.h`, `arch/x86/kernel/cpu/amd.c`, `mm/vmalloc.c` (its first 80 KB verbatim, the rest summarised).
- FreeBSD (cgit.freebsd.org): commit 1b8e5c02f5c0, "amd64: fix INVLPGB range invalidation" (Apr 2026), which quotes AMD's manual; `sys/amd64/amd64/mp_machdep.c`.
- AMD64 Architecture Programmer's Manual vol. 2, rev. 3.38 (Nov 2021): EFER.TCE, INVLPGB's place among the TLB instructions. Vol. 3's INVLPGB page itself could not be had (amd.com's link gave 404; older copies predate it); its text here is FreeBSD's quote.

## Why every core

- A core may load a TLB entry for any mapped address ahead of use, so a core that never touched a buffer can still hold its translation [inf, from Intel's SDM 4.10.2.3 and AMD's vol. 2: speculative fills]. Once the page behind it goes back to the buddy, that entry reaches the next owner's memory.
- Until now only the boot core changed mappings and flushed only itself (`docs/architecture/smp.md`, "Not yet").

## Linux's flush of kernel addresses

- `flush_tlb_kernel_range`: past `tlb_single_page_flush_ceiling` (33 pages) everything, else page by page; with `X86_FEATURE_INVLPGB` by `invlpgb_flush_all` or `invlpgb_kernel_range_flush`, otherwise `on_each_cpu(do_flush_tlb_all | do_kernel_range_flush, info, 1)` [read].
- Kernel ranges go to **every** online core: the skip of lazy cores (`should_flush_tlb`) belongs to user address spaces' `native_flush_tlb_multi` only [read].
- `invlpgb_kernel_range_flush` cuts a range into pieces of at most `invlpgb_count_max` pages, then one `__tlbsync()`: "INVLPGB has a limit on the size of ranges it can flush" [read].
- Preemption is off from the INVLPGB to its TLBSYNC, as TLBSYNC "waits for INVLPGB instructions originating on the same CPU" [read].

## INVLPGB and TLBSYNC

- **Feature:** CPUID `0x80000008` EBX bit 3, "INVLPGB and TLBSYNC instructions supported" [read: Linux's `cpufeatures.h`]. Zen 3 and later [unverified].
- **Count:** "ECX[15:0] contains a count of the number of sequential pages to invalidate in addition to the original virtual address ... A count of 0 invalidates a single page ... The maximum count supported is reported in CPUID function 8000_0008h, EDX[15:0]" [read: AMD's text, as FreeBSD quotes it]. Linux: `invlpgb_count_max = (cpuid_edx(0x80000008) & 0xffff) + 1` [read].
- **Stride:** ECX[31] steps 2 MiB instead of 4 KiB [read]. FreeBSD used it on 2 MiB-aligned ranges and corrupted memory on Zen 4 and Zen 5 EPYC: where a range held 4 KiB pages, each 2 MiB step flushed only its first page. The fix uses 4 KiB steps only [read].
- **rAX:** the address in bits 63:12; flags VA (bit 0), PCID (1), ASID (2), include global (3), final translation only (4), include nested (5); "If neither bits are set, *any* address in the specified range matches" [read: Linux's `tlb.h`]. EDX holds the ASID (15:0) and PCID (from bit 16); a host's ASID is 0 [read].
- **What each passes:** FreeBSD `INVLPGB_GLOB | INVLPGB_VA | va` [read]. Linux's `__invlpgb` always adds the ASID bit (ASID 0, the host) [read], but its `invlpgb_flush_addr_nosync` passes only `INVLPGB_FLAG_INCLUDE_GLOBAL` with no VA bit [read], which by its own comment matches any address: correct, but wider than the range [inf].
- **Bugs:** Linux clears INVLPGB on every Zen 2, "Correct misconfigured CPUID on some clients" [read]. On Zen 5 without CPUID `0x80000021` EAX bit 4 (`TLBSYNC_SFW_NO`, "TLBI Erratum #1718 fixed in microcode") it issues TLBSYNC twice (`X86_BUG_TLBI`) [read].
- **Zen models** (Linux's `bsp_init_amd`): Zen 2 is family `0x17`, models `0x30-0x4f`, `0x60-0x7f`, `0x90-0x91`, `0xa0-0xaf`; Zen 5 is family `0x1a`, models `0x00-0x2f`, `0x40-0x4f`, `0x60-0x7f`, `0xd0-0xd7` [read].
- **EFER.TCE:** clear, an invalidation also drops every cached upper-level entry; set, only those leading to the page. "For software using INVLPGB ... controlled by the EFER.TCE value on the processor executing the INVLPGB" [read: AMD vol. 2]. We leave it clear [inf].
- **QEMU:** its software CPU does not offer INVLPGB, so that path is tested by unit tests and, later, on the dev PC [unverified].

## Batching: Linux's lazy purge

- `free_unmap_vmap_area` clears the tables without a flush (unless page debugging); the range waits on a purge list [read].
- `lazy_max_pages()`: `fls(num_online_cpus()) × 32 MiB / PAGE_SIZE`, "the maximum amount of virtual address space we gather up before attempting to purge with a TLB flush" [read]. Past it, `schedule_work(&drain_vmap_work)` [read].
- `__purge_vmap_area_lazy` flushes `[lowest start, highest end)` once, then gives the ranges back [read]; it also runs when an allocation finds no addresses (`reclaim_and_purge_vmap_areas`) [read].
- `vfree` gives the pages back at once; only the addresses wait for the flush [unverified: summarised].
- In an interrupt, `vfree` hands the whole free to `vfree_atomic`, a lock-free list emptied by a work item [unverified: summarised], as its area lock is not taken with interrupts off [inf].

## Our plan

- **Stage 1, the flush:** `mm/tlb` flushes a range on every core. With INVLPGB: pieces of at most the CPUID count, 4 KiB steps, VA, global and ASID 0 flags (FreeBSD's, the narrow match), all above the 33-page ceiling, then TLBSYNC (twice on Zen 5 without the fix); not on Zen 2. Without: this core flushes, then the call-function interrupt asks every other core to flush the same way and waits [inf].
  - A flush that must reach other cores while interrupts are off, so it cannot ask them, panics: a skipped flush is a quiet use-after-free [inf].
  - A boot check: every core reads a page, so its TLB holds it; the boot core remaps it and flushes; every core must read the new page [inf].
- **Stage 2, the list:** a freed vmalloc or device range is unmapped and waits, pages and addresses both, as Managarm (where Linux frees the pages first) [inf]. One flush of the span of all waiting ranges, then the pages and the addresses go back. It runs past Linux's cap, when the buddy runs out (a reclaimer, as the slab is), and when no addresses fit. A purge that cannot flush puts the list back [inf].
  - The area's records are taken before its lock, as Linux's preload, so nothing allocates under it and a purge from the buddy's reclaim never meets its own lock [inf].
- **Stage 3, interrupts off:** a free only unmaps and queues; the area's lock already shuts interrupts out and the tables change by compare-exchange, so a free in an interrupt handler is safe without Linux's `vfree_atomic` [inf]. The purge waits for a free or a request with interrupts on.
- **Cost:** nothing when idle. A free costs a list link; a purge one interrupt a core (none with INVLPGB) for every waiting range together.
