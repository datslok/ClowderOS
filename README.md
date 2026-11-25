# ClowderOS

ClowderOS is an operating system written from scratch in C, its kernel, Whisker, included. It is made for games, productivity and media, and it may be techy: it is not meant for everyone.

Inside, the design is its own. At its edges it speaks Linux's language: programs see Linux's system calls, `/dev`, `/proc` and `/sys`, and NVIDIA's open kernel module sees the Linux kernel functions it expects. So Steam, Proton and NVIDIA's own driver can run on it unchanged.

- [ROADMAP.md](ROADMAP.md): what is built and what comes next
- [docs/OS_GUIDE.md](docs/OS_GUIDE.md): how it works, a chapter per phase, for a reader who is not a programmer
- [docs/research/OS_PLAN.md](docs/research/OS_PLAN.md): how it is designed and why

**Status:** phase 0, foundations, is built: the toolchain, the tests and checks, and a stub kernel that Limine boots in QEMU. It closes once the owner has checked it. Next, phase 1: "Hello" on screen.

## Requirements

Windows with **MSYS2** (UCRT64): Clang, lld, make, Python, and QEMU with OVMF, its UEFI firmware. Versions: [docs/architecture/build.md](docs/architecture/build.md).

After cloning, turn on the privacy check's git hooks once: `git config core.hooksPath tools/githooks` ([docs/architecture/personal-check.md](docs/architecture/personal-check.md)).

It runs in QEMU. Later it will also run on a real PC from a USB stick; it is never installed.

## Build and run

From the repo root, with MSYS2's `ucrt64\bin` and `usr\bin` on `PATH`:

| Command | Does |
|---|---|
| `make` | Builds the kernel, its boot folder `build/boot/` and the Windows test program |
| `make test` | Runs every test and check, the boot test included |
| `make boot-test` | Boots the kernel in a hidden QEMU; passes when the kernel reports back, in seconds |
| `python -I tools/qemu_run.py <name> --screendump` | Boots `build/boot/` hidden for 10 s; the serial log in `build/<name>.log`, the screen in `build/<name>.png` |

How the build, the tests and the QEMU runner work: [docs/INDEX.md](docs/INDEX.md).
