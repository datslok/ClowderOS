# An OS from scratch: research and plan

How ClowderOS gets from nothing to Overwatch on an RTX 5080, what others learned on the way, and the order of work. Written Nov 25, 2026, before any code.

ClowderOS is an operating system for games, productivity and media, for one techy user. The kernel is written from scratch in C. It speaks Linux's language at both edges: toward programs, so Steam, Proton and Linux software run unchanged, and toward NVIDIA's open kernel module, so the GPU works (`CLAUDE.md`, Decisions).

Tags: **[read]** is stated in a source, **[inf]** is our inference.

## Sources

- Kernels that speak Linux: Managarm (github.com/managarm/managarm, managarm.org/2026/10/18/oct-update.html), Asterinas (github.com/asterinas/asterinas, its compatibility table at asterinas.github.io/book, the ATC'25 paper arxiv.org/html/2506.03876v1), gVisor's amd64 table (gvisor.dev/docs/user_guide/compatibility/linux/amd64), Kerla (github.com/nuta/kerla), Fuchsia's Starnix (RFC-0082 at fuchsia.dev), FreeBSD's linuxulator-steam-utils (github.com/ericbsd/linuxulator-steam-utils), WSL1 vs WSL2 (learn.microsoft.com/windows/wsl/compare-versions).
- Which system calls matter: the Loupe paper, ASPLOS'24 (arxiv.org/html/2309.15996v1); Linux's `arch/x86/entry/syscalls/syscall_64.tbl`.
- NVIDIA: listed in `docs/research/NVIDIA.md`.
- Steam and Proton: listed in `docs/research/STEAM.md`.
- Kernel basics: the Limine protocol (github.com/limine-bootloader/limine-protocol), osdev.wiki (UEFI, Limine Bare Bones, GCC Cross-Compiler), QEMU's docs (WHPX, GDB, QMP), uACPI (github.com/uACPI/uACPI), kernel docs on physical memory, EEVDF and sched_ext, CachyOS's wiki, Phoronix on scx_lavd, kernel docs on ext4 and KMS.
- History: Wikipedia on SerenityOS, Redox and Haiku; seL4's performance page.

## The whole picture

```
Overwatch (a Windows game)
  -> Proton: Wine + DXVK (DirectX 11 -> Vulkan)        existing, unchanged
  -> Steam and its runtime container                   existing, unchanged
  -> NVIDIA's own Vulkan driver (or Mesa's NVK)        existing, unchanged
  -> glibc and the rest of Linux's user space          existing, unchanged
==== Linux's system calls: the boundary =============================
  -> the ClowderOS kernel                              ours
  -> NVIDIA's open kernel module + our glue            theirs + ours
  -> RTX 5080, NVMe drives, USB, network               hardware
```

Everything above the line is a Linux program, and it cannot tell what kernel answers it, as long as the answers are right. That is the whole trick, and it is the same one FreeBSD, Managarm and Asterinas use. A happy side effect: we never build that software ourselves. Programs compiled for Linux, taken from an ordinary distribution's packages, run as they are [inf].

## How far from scratch gets

| Project | Started | Where it is |
|---|---|---|
| Haiku | 2001 | Beta 6 in Aug 2026, still no 1.0 after 25 years [read] |
| Redox (Rust, microkernel) | 2015 | 0.9.0 in Sep 2024, "pre-stable" [read] |
| SerenityOS (C++, monolithic) | 2018 | A full desktop; its founder left in 2024 to build the Ladybird browser [read] |
| Managarm (microkernel, speaks Linux) | about 2014 | KDE Plasma 6 "usable for daily use", WebKit browser, Intel GPU driver; NVIDIA waiting on fixes (Oct 2026) [read] |
| Asterinas (Rust, speaks Linux) | about 2022 | 240+ system calls, 100K+ lines, 50+ contributors in about 3 years [read] |

**What it means here [inf]:** this is years of bursts, not months. So the plan is ordered to give something real at every phase: a shell you can type in long before a desktop, a desktop long before Steam. Speaking Linux is what makes that possible, because each new system call unlocks programs that already exist.

## The kernel's shape

A **monolithic** kernel keeps drivers, files and memory inside one program running with full rights (Linux, SerenityOS). A **microkernel** keeps only the essentials inside and runs drivers as separate programs that talk by messages (Managarm, Redox, seL4).

- A message between programs costs about 720-770 CPU cycles on seL4, the fastest microkernel [read]: about 0.15 µs, tiny next to a 4.17 ms frame at 240 Hz [inf].
- The real cost is elsewhere: extra copies and hand-offs in the graphics and input paths, and more machinery to build before anything works [inf].
- NVIDIA's module expects to live inside the kernel with direct access to memory and interrupts [read, its structure below].

**Decided: monolithic** (the user's choice, Nov 25, 2026, asked for performance), with clean interfaces between parts so they stay testable. A driver call is one trip into the kernel instead of several message hops, which matters most for input latency; it is the simpler path for one person; the NVIDIA module wants it; nothing in the Linux interface depends on the choice [inf].

## Booting

When the PC starts, its firmware (UEFI) looks for `/EFI/BOOT/BOOTX64.EFI` on a FAT partition and runs it [read]. That is also how a USB stick boots, so the real PC can try ClowderOS without touching Windows.

| Option | For | Against |
|---|---|---|
| **Limine**, an existing boot loader (BSD licence) | Hands the kernel a clean start: memory map, the screen's framebuffer, all cores started and waiting, the kernel mapped high in memory [read]. The common choice for hobby kernels | Not ours; one more dependency |
| **Our own UEFI loader** | Teaches how the firmware hands over a machine | Firmware quirks (a 5-minute watchdog, memory-type bugs) [read]; weeks before the kernel's first line |

**Decided: Limine first, our own loader later** (the user's choice, Nov 25, 2026). Booting is the least interesting part of the kernel, and Limine's protocol is small enough to replace later without the kernel noticing: our loader will hand over the same way [inf].

**Secure Boot** refuses unsigned loaders. It has to be off, or our own key enrolled in the firmware [read]. Some Windows games' anti-cheat wants Secure Boot on, so switching it off and on each time costs something [inf]. Enrolling our own key is the cleaner end state, for later.

## Toolchain and testing

- **Compiler: Clang with lld.** The MSYS2 GCC we have makes Windows programs (PE files), and a kernel must be an ELF file. Clang can make ELF for any target out of the box (`-target x86_64-unknown-none-elf`), so no cross-compiler needs building [read, osdev.wiki; the choice inf]. Flags from Limine's template: `-ffreestanding -mno-red-zone -mcmodel=kernel`, no SSE in the kernel [read].
- **Build: make** (the user's choice, Nov 25, 2026). The kernel and the Windows test programs need different compilers' settings, two rules in make but two wired-together setups in CMake; Limine and uACPI are a few files to list; Clang's `-MJ` gives VS Code its `compile_commands.json`. Ocelot chose CMake + Ninja for one compiler, CMake libraries (SDL3, BoringSSL) and thousands of files; a no-op `make` costs about 0.75 s at 658 files in GameEngine, so Ninja is the fix if that ever bites [read, inf].
- **QEMU** pretends to be a whole PC, with UEFI firmware (OVMF). With `-display none` and `-serial file:...` it runs with no window, the kernel's messages going to a log; `isa-debug-exit` lets a test kernel end QEMU with an exit code (always odd: `(value << 1) | 1`) [read]. QMP, QEMU's command channel, takes `screendump` and `quit` [read]. This is GameEngine's hidden copy and `--send`, for an OS: a `drive-qemu` skill.
- **Speed:** Windows' own hypervisor (WHPX) speeds QEMU up, but it breaks on guests that touch device memory with SSE or AVX instructions [read], which Linux programs do. So plain emulation stays as the fallback [inf].
- **Debugger:** QEMU's GDB stub (`-s -S`) shows each core as a thread [read].
- **Three kinds of tests [inf]:**
  - **Unit tests on Windows.** The kernel's logic (allocators, page tables, the scheduler's choices, ELF and ext4 parsing) is written as plain C that needs no hardware, and runs in an ordinary test program, as GameEngine's games run headless. Our own small C test framework, after Ocelot's: both values printed, a failed check lets the test go on.
  - **Boot tests in QEMU.** A test kernel boots hidden, runs its checks, exits with a code. Seconds each.
  - **Linux's own test suites** (LTP, gVisor's system-call tests, kselftest), booted in QEMU, with a checked-in list of tests expected to fail that shrinks as features land. Asterinas and Starnix both work so [read]. They are to ClowderOS what test262 is to Ocelot.
- **Determinism:** the kernel reads time only through its clock interface, so tests can use a fake clock (Ocelot's rule) [inf].

## Memory, interrupts, time, cores

- **Physical memory:** a buddy allocator (blocks of 2^k pages that split and merge with their "buddy"), with per-core caches in front, as Linux does [read]. A slab allocator on top for small objects. One memory node on this CPU, so no NUMA [inf].
- **Paging:** 4-level page tables, the kernel in the top half of every address space.
- **ACPI** is how the firmware describes the machine (cores, interrupt routing, power). Its tables include bytecode that must be interpreted. **uACPI** is a small MIT library for that, used by Managarm and about 20 hobby kernels, claiming 1.75-2x faster loading than Intel's ACPICA on real hardware [read]. An interpreter for ACPI's bytecode teaches little about kernels [inf]. **Decided: uACPI** (the user's go, Nov 25, 2026), boxed in so it can be replaced: only `src/acpi/` includes it, the rest of the kernel calls our own small interface (power off, interrupt routing), and the plain tables (cores, interrupt controllers) are parsed by our own code. **When:** in phase 6, before PCI, once the clock, sleeping locks and PCI configuration it needs all exist, none a stand-in (the user's go, Dec 2, 2026; `docs/research/ACPI.md`).
- **Interrupts:** x2APIC per core, IOAPIC for old devices, MSI-X for modern ones (NVMe, the GPU) [inf].
- **Time:** the invariant TSC, a counter ticking at a fixed rate whatever the CPU's clock speed, is what Linux prefers when present [read]. Whether Zen 4 has the TSC-deadline timer is unconfirmed: detect it at boot, fall back to the local APIC timer [read, inf].
- **Cores:** Limine starts all 16 threads and parks them; the kernel releases each [read].

## The scheduler, for games

The scheduler decides which thread runs on which core next. For games it decides frame pacing: whether frames arrive evenly.

- Linux's scheduler since 6.6 (Oct 2023) is **EEVDF**: each thread is owed CPU time ("lag") and has a virtual deadline; the eligible thread with the earliest deadline runs [read]. Since 6.12 (Nov 2024), **sched_ext** lets schedulers be loaded as programs [read].
- **scx_lavd**, written for Valve's Steam Deck, matched or beat EEVDF on average frame rate and 1% lows (Apr 2024) [read]. CachyOS, a gaming distribution, runs a 1000 Hz tick and the BORE scheduler by default [read].
- The 7800X3D has all 8 cores on its cache die, so none of the dual-die placement problems other X3D chips have; keeping a game's threads off each other's twin hyperthread still matters [read, inf].

**Here [inf]:** an EEVDF-style scheduler, plus a game mode that favours the foreground game's threads. Measured with frame-time traces, not by feel alone.

## Speaking Linux

x86-64 Linux has **386** system calls [read]. Nobody implements all of them:

| Project | Implemented |
|---|---|
| gVisor | 292 of 352 (228 fully) [read] |
| Asterinas | 243 of 335 listed [read] |
| Kerla (abandoned) | 63 partly [read] |

- **Most programs need few:** 148 system calls cover all of 116 server programs, and half of OSv's 62 programs need only 37. About half of those called can be stubbed or faked at first; `futex` cannot [read, Loupe].
- **The order of work:** measure what a target program calls (`strace -f -c` on a real Linux) and build that set; Loupe works this way, and Starnix staged it as static "hello", then dynamic "hello", then real programs, then LTP [read].
- **WSL1's lesson:** Microsoft replaced its translation layer with a real Linux kernel for "file system performance" and "full system call compatibility" [read]. The long tail and the file system's exact behaviour are where compatibility is lost [inf]. Speaking Linux natively rather than translating avoids the layer, not the long tail.

## Files and storage

- **File system: ext4,** the Linux standard, read-only first, then writing. Writing means its checksums (crc32c) and its journal, which is stored big-endian while the rest is little-endian [read].
- **What Steam needs:** Unix permissions and case-sensitive names (Proton fails on NTFS and exFAT), plus symlinks, files over 4 GB, `mmap`, `fsync`, `inotify` [read, inf].
- **IMPORTANT, safety:** the dev PC's NVMe drives hold Windows and every project. The kernel writes only to disks named in an allow list by serial number, kept in a git-ignored file; everything else is read-only in code, not by convention. Later, the IOMMU (AMD-Vi) stops a buggy driver's DMA from writing where it should not [inf].

## Drivers for this PC

Each is built against QEMU's emulated device first, then the real one.

| Device | Driver | Notes |
|---|---|---|
| NVMe drives | NVMe | One admin and one I/O queue pair is enough to start [read]; a few hundred lines when polled [inf] |
| AMD USB controllers | xHCI, then HID | Keyboard and mouse; a 1000 Hz mouse needs a 1 ms interrupt interval [inf] |
| USB audio devices | USB Audio Class 2 | On the dev PC all the audio is USB. Needs isochronous transfers, the hardest part of USB [inf]. Haiku has one [read] |
| RTX 5080's HDMI and DisplayPort audio | HD Audio | A standard HD Audio controller on the card [inf, to check] |
| Realtek RTL8125 2.5 GbE | Our own | No public datasheet; Linux's `r8169` (GPL) can be read to learn, not copied; needs Realtek's firmware file [read] |
| USB webcam | UVC | Later |

## The GPU: NVIDIA's module inside our kernel

The full research: `docs/research/NVIDIA.md`. In short:

- **The seam:** the module's OS-neutral core (about 2M lines) calls the OS through 166 `os_*` and 188 `nv_*` functions; Linux's glue implements them [read]. Haiku ported at that seam in about 3,300 lines, but only for Turing and Ampere so far [read].
- **NVIDIA's own driver unchanged has been done:** FreeBSD runs NVIDIA's unmodified Linux Vulkan and OpenGL libraries through its Linux layer, version-locked to the kernel module [read]. So the "fake ID" works when the device files and ioctls match exactly.
- **The display side needs our own DRM core** for what `nvidia-drm` uses: modesetting, buffers, sync objects [read, inf].
- **DLSS and Reflex** come only with NVIDIA's own driver [read]; NVK is the fallback.

## The desktop

- **A compositor** owns the screen: it takes each program's window contents and draws them together. Programs talk to it over Wayland, a protocol on Unix sockets [inf].
- **What one needs from the kernel:** DRM and KMS, `/dev/input` devices (evdev), a udev-style device list, `memfd`, `epoll`, `timerfd`, `signalfd`, `eventfd`, and Unix sockets that pass file descriptors [read, inf].
- **Steam's client needs an X11 server and D-Bus** [read, secondary]: Xwayland, which runs inside a Wayland compositor.
- **Here [inf]:** Weston (an existing compositor) first, as a test that the kernel's side is right; then our own compositor in C, with game mode, VRR and HDR (Wayland's colour-management protocol merged Feb 2025 [read]). KDE Plasma stays possible, as Managarm shows.

## Steam and Proton

The full research: `docs/research/STEAM.md`. In short:

- **Steam's container** needs user, mount and PID namespaces; FreeBSD lacks them, which is where its Steam struggles [read].
- **Proton** needs `futex_waitv`, `/dev/ntsync` and syscall user dispatch; Steam still needs 32-bit system calls, an X11 server (Xwayland) and D-Bus [read].
- **Overwatch** works: its anti-cheat is mostly server-side, and Warden runs inside the game, seeing only Wine [read, inf]. Kernel-level anti-cheat (Riot's Vanguard) never will.

## What is not written by hand

| Piece | Why | Instead |
|---|---|---|
| NVIDIA's kernel module and GSP firmware | The card is undocumented; the firmware is a closed blob | Ported behind our glue |
| GPU user space, Mesa | Millions of lines of GPU-specific work | NVIDIA's own driver, NVK as the fallback |
| glibc, Steam, Proton, Wine, DXVK, Xwayland, D-Bus, coreutils | Already Linux programs: the point of speaking Linux | Prebuilt binaries from a distribution |
| The boot loader | Little to learn, easy to swap later | Limine (recommended), our own later |
| ACPI's bytecode interpreter | A big chore with little kernel in it | uACPI, boxed in `src/acpi/` |
| Realtek's NIC firmware | A blob the chip needs | Realtek's file, as Linux loads it |

**By hand:** the kernel (memory, scheduler, processes, system calls, file systems, the network stack), every other driver, the DRM core, the compositor, the desktop, game mode, the installer; our apps in Caracal (`APPS.md`).

## Plan (the roadmap's phases)

Each ends in something you can run and see.

| Phase | Builds | Milestone |
|---|---|---|
| 0 | Repo, Clang build, C test framework, docs check, hooks, visible runner, QEMU runner, `drive-qemu` | A test kernel boots hidden in QEMU, logs over serial, exits with a code |
| 1 | Boot with Limine, framebuffer console with our own font, serial log, panic screen | "Hello" on screen in QEMU |
| 2 | Memory map, buddy allocator, paging, slab, kernel heap | Memory stats on screen; stress tests pass |
| 3 | The first real boots from a USB stick, the test laptop (Intel) before the dev PC; interrupts and exceptions, ACPI, x2APIC, IOAPIC, TSC timer, all 16 threads | A clock and a counter per core, in QEMU and on the real PC |
| 4 | Threads, scheduler, user mode, system calls, ELF loading | A static Linux "hello world" runs unchanged |
| 5 | Files: VFS, initramfs, tmpfs, `/dev`, `/proc`, pipes, `fork`, `exec` | A static busybox shell |
| 6 | PCI, xHCI, USB keyboard and mouse | Typing into the shell on the real PC |
| 7 | NVMe, ext4 read then write, the disk allow list | An ext4 image mounted; the real drives read-only |
| 8 | `mmap` of files, `futex`, signals, threads by `clone`, glibc's loader; LTP and gVisor suites with expected failures | bash and python from a distribution; pass rates tracked |
| 9 | virtio-net, RTL8125, our TCP/IP, sockets | `curl` fetches an HTTPS page |
| 10 | Unix sockets with fd passing, `epoll` and friends, evdev, DRM on the firmware framebuffer, Weston, then our compositor | A terminal window on our own desktop |
| 11 | PCIe, MSI-X, IOMMU, NVIDIA glue, GSP boot, nvidia-modeset, the DRM core | `vkcube` on the RTX 5080, then GameEngine |
| 12 | USB Audio Class 2, HD Audio over HDMI, the ALSA interface, PipeWire | Music through a USB audio device |
| 13 | Namespaces, ia32 system calls, Xwayland, D-Bus | Steam logs in; a native Linux game runs |
| 14 | `futex_waitv`, ntsync, syscall user dispatch | A DirectX 11 game through Proton, then Overwatch |
| 15 | Browser (Firefox, Ocelot when ready), video, files, settings, installer | A day of normal use |
| 16 | Game mode, VRR, HDR, 240 Hz modes, sleep, updates | Polish |

Later and optional: our own UEFI loader, Secure Boot with our own key, webcams.

## How the work is run

GameEngine's workflow, in Ocelot's newer form: research before building, tests first with planted bugs, `ROADMAP.md` as the truth, feature branches, docs kept small by `tools/docs_check.py` and hooks, LF line endings everywhere [inf]. What changes for an OS:

- **Hidden runs are QEMU runs:** no window, a serial log, seconds long, closed in the same step; a hook catches any QEMU left running.
- **Real boots (the test laptop first, then the dev PC) only when the user asks,** from a USB stick, with the disk allow list in force.
- **Settings and commands:** kernel settings in one named place each, reachable from the kernel's command line; a command channel over serial so a running kernel can be asked for state, as GameEngine's `--send` [inf].
- **Idle costs nothing:** no timer ticks on idle cores, so the OS stays out of a game's way (Ocelot's lightweight goal) [inf].

## Open questions (for the user, one at a time)

- Licence: decided later (the user's choice, Nov 25, 2026). The repo stays private with no licence until then; an OSI licence (MIT recommended) is needed before ClowderOS is ever shared with NVIDIA's firmware.
