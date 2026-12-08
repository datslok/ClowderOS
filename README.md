# ClowderOS

ClowderOS is an operating system written from scratch in C, its kernel, Whisker, included. It is made for games, productivity and media, and it may be techy: it is not meant for everyone.

Inside, the design is its own. At its edges it speaks Linux's language: programs see Linux's system calls, `/dev`, `/proc` and `/sys`, and NVIDIA's open kernel module sees the Linux kernel functions it expects. So Steam, Proton and NVIDIA's own driver can run on it unchanged. Its own apps are written in Caracal, the author's own programming language.

- [ROADMAP.md](ROADMAP.md): what is built and what comes next
- [docs/OS_GUIDE.md](docs/OS_GUIDE.md): how it works, a chapter per phase, for a reader who is not a programmer
- [docs/research/OS_PLAN.md](docs/research/OS_PLAN.md): how it is designed and why

**Status:** phases 1 to 3 are done. The kernel checks what its boot loader hands it, logs to the serial port and to the screen in its own font, says hello, and when something goes wrong, panics with the call stack's names and a cat. It runs on its own page tables, never writable and executable at once, at a random place in memory, and hands out memory of any size (`kmalloc`, `vmalloc`), catching every double free, with a hardened heap seeded from the CPU's random numbers. It takes interrupts, keeps time on every core with no timer ticking while idle, wakes every core itself, and reports machine checks. It boots in QEMU and on an old test laptop from a USB stick. Now phase 4: threads on every core under Linux's EEVDF scheduler, and the first programs in user mode, calling the kernel by Linux's system call numbers. It loads real Linux programs and gives them memory as they ask for it, and ordinary C programs, linked with Linux's two main C libraries (musl and glibc), print their hello unchanged; next, processes with IDs and limits.

## Requirements

Windows with **MSYS2** (UCRT64): Clang, lld, make, Python, and QEMU with OVMF, its UEFI firmware. Versions: [docs/architecture/build.md](docs/architecture/build.md).

After cloning, turn on the privacy check's git hooks once: `git config core.hooksPath tools/githooks` ([docs/architecture/personal-check.md](docs/architecture/personal-check.md)).

It runs in QEMU. From phase 3 it also runs on real machines from a USB stick, an old test laptop first; it is never installed.

## Build and run

From the repo root, with MSYS2's `ucrt64\bin` and `usr\bin` on `PATH`:

| Command | Does |
|---|---|
| `make` | Builds the kernel, its boot folder `build/boot/` and the Windows test program |
| `make test` | Runs every test and check, the boot tests included |
| `make boot-tests` | Boots the kernel in a hidden QEMU, once per boot test (a normal boot, panics and bad frees on purpose, the screen read back, settings, the stress test), seconds each |
| `python -I tools/qemu_run.py boot-screen-test --boot build/boot-screen-test --visible` | Boots a boot test's folder (here the screen test's, built by `make boot-tests`) in a QEMU window, until you close it |
| `python -I tools/qemu_run.py <name> --screendump` | Boots `build/boot/` hidden for 10 s; the serial log in `build/<name>.log`, the screen in `build/<name>.png` |

How the build, the tests and the QEMU runner work: [docs/INDEX.md](docs/INDEX.md).
