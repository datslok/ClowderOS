# Source layout

The kernel's folders under `src/`, lowest layer first. A folder includes only from folders in lower layers; folders in the same layer never include each other. Includes are written from the `src` root with the folder, never `../`.

| Layer | Folder | Holds |
|---|---|---|
| 0 | `lib/` | Freestanding basics: memory and string functions, little-endian loads from unaligned bytes, formatting, UTF-8 decoding, the command line's words and values, ELF symbol tables, lists, red-black trees, the ID tree, bitmaps, checked arithmetic, crc32c, ChaCha20 and the random generator on it, time units, typed command lines and their table, the stress tests' pattern, Linux's rate limit, Linux's heapsort, Linux's saturating reference count, the exception table's sort and search. No hardware, so the Windows unit tests build it too |
| 1 | `arch/` | x86-64: instructions, registers and MSRs, port I/O, descriptor tables, the interrupt and `syscall` entry stubs, the switch between kernel stacks, per-core data, spinlocks, the sleeping reader-writer lock's state, sequence counts, copies from user memory, the code patched at boot |
| 2 | `boot/` | Limine's hand-over read into our own boot information; the only folder including Limine's header, so the loader can be swapped |
| 2 | `settings/` | Kernel settings, each in one named place, set from the kernel's command line; below every system that declares settings |
| 3 | `log/` | Serial output, log levels, the framebuffer console and its font, the panic screen |
| 4 | `mm/` | Physical memory (the buddy allocator, per-core caches), page tables, address spaces' tables and regions (below the scheduler, which switches them), the slab allocator, the kernel heap, the vmalloc area and device mappings, the TLB flush, the memory stats and stress test |
| 4 | `random/` | The kernel's random numbers: a base generator seeded at boot and reseeded from the CPU's RDSEED and RDRAND, a ChaCha20 generator a core keyed from it (`lib/random.h`) |
| 4 | `speculation/` | The defence chosen against each speculation flaw of the CPU, as Linux's defaults and settings; what a thread asks for by `prctl`, and when a core's branch guesses are dropped |
| 5 | `acpi/` | ACPI tables by our own code; the only folder including uACPI |
| 6 | `irq/` | Exceptions, the interrupt table, x2APIC, IOAPIC, the old 8259 masked, vectors a core, NMIs, work run after an interrupt |
| 7 | `time/` | The TSC, the HPET, PM timer and PIT, the clock interface (real and fake), the timers a core, the shared timer when no APIC timer works |
| 7 | `smp/` | Starting the other cores (the trampoline), the topology, the TSC checked across cores, calls across cores, stopping them, their backtraces |
| 8 | `mce/` | The machine-check banks: set up a core, corrected errors by interrupt or polled on the kernel's timer, the #MC's grades |
| 8 | `sched/` | Threads and their IDs, the scheduler, wait queues, sleeping reader-writer locks |
| 9 | `bus/` | PCI (ECAM, MSI-X), the USB core |
| 10 | `block/` | Block devices as plug-ins; the disk allow list, enforced here |
| 10 | `input/` | Input events, as Linux's evdev |
| 10 | `netdev/` | Network devices as plug-ins |
| 10 | `sound/` | Sound devices as plug-ins, the ALSA interface |
| 10 | `drm/` | The display core: modesetting, dumb buffers, GEM, PRIME, sync objects |
| 11 | `drivers/` | One subfolder a driver (virtio, NVMe, xHCI, HID, PS/2, USB storage, RTL8125, HD Audio, USB audio), each registering with its core |
| 12 | `fs/` | The VFS, mounts, initramfs, tmpfs, `/dev`, `/proc`, `/sys`, ext4 |
| 13 | `net/` | Our TCP/IP stack, sockets |
| 14 | `proc/` | Processes, ELF loading, signals, namespaces |
| 15 | `nvidia/` | The glue answering the Linux kernel functions NVIDIA's open module calls |
| 16 | `syscall/` | Linux's system call table and its handlers; the entry's dispatch, the page fault on user memory under its space's lock, the work before a return to user mode, user threads started |
| 17 | `init/` | The kernel's entry: brings each system up in order |
| 17 | `vdso/` | The library mapped into every program: built apart, runs in user mode, included by nothing; shares the kernel's clock code and system call numbers |

Outside `src/`: `external/` (Limine, uACPI, later NVIDIA's module; vendored unmodified), `tests/` (unit tests on Windows, boot tests in QEMU), `tools/` (scripts), `docs/`.

Planned from `docs/research/OS_PLAN.md` and changed as code shows a better order; each change says why in `docs/BUILDLOG.md`. Folders are created as phases need them: `lib/`, `arch/`, `boot/`, `settings/`, `log/`, `mm/`, `random/`, `speculation/`, `acpi/`, `irq/`, `time/`, `smp/`, `mce/`, `sched/`, `proc/`, `syscall/`, `vdso/` and `init/` exist so far. `tools/docs_check.py` checks includes against this table.
