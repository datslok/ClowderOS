# ClowderOS

ClowderOS is an operating system written from scratch in C, its kernel, Whisker, included. It is made for games, productivity and media, and it may be techy: it is not meant for everyone.

Inside, the design is its own. At its edges it speaks Linux's language: programs see Linux's system calls, `/dev`, `/proc` and `/sys`, and NVIDIA's open kernel module sees the Linux kernel functions it expects. So Steam, Proton and NVIDIA's own driver can run on it unchanged.

- [ROADMAP.md](ROADMAP.md): what is built and what comes next
- [docs/research/OS_PLAN.md](docs/research/OS_PLAN.md): how it is designed and why

**Status:** phase 0, foundations, done: the toolchain, the tests and checks, and a stub kernel that Limine boots in QEMU. Next, phase 1: "Hello" on screen.

## Requirements

After cloning, turn on the privacy check's git hooks once: `git config core.hooksPath tools/githooks` ([docs/architecture/personal-check.md](docs/architecture/personal-check.md)).

Windows with **MSYS2** (UCRT64): Clang, lld, make and QEMU (with OVMF, its UEFI firmware). Versions: [docs/architecture/build.md](docs/architecture/build.md). It runs in QEMU, or on a real PC from a USB stick; it is never installed.
