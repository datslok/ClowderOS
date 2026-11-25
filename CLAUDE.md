# ClowderOS

An operating system written from scratch, its kernel included, for games, productivity and media. Techy is fine: it is not meant for everyone. Same workflow as the user's GameEngine and Ocelot projects (where they live: `CLAUDE.local.md`, git-ignored).

## Privacy

**Rule (the user's, Nov 25, 2026): never any personal information in the repo, so it can go public.** No names, emails, usernames, local paths (`C:\Users\...`), serial numbers, keys or details of the user's own devices, in files or commit messages. Machine-specific values (the disk allow list's serials) live in git-ignored local files beside a committed example template; local notes go in `CLAUDE.local.md`. Commits carry only the user's chosen git identity.

## Status

Planning (Nov 25, 2026). Research and plan written: `docs/research/OS_PLAN.md` (phases, open questions), `docs/research/NVIDIA.md` (the GPU path), `docs/research/STEAM.md` (Steam, Proton, anti-cheat). No repo, roadmap or code yet. Every open question answered and `ROADMAP.md` written (Nov 25, 2026). Next, after the user's go: phase 0, starting with the private repo.

## Roadmap

**Rule (the user's, Nov 25, 2026): `ROADMAP.md` is the truth for unbuilt work.** When a step is split into stages, they go on it at once as indented numbered lines under the step (`  - [ ] 1. ...`), so a stopped session can pick up from the roadmap. Each stage's commit ticks or rewrites its line and names the branch.

## Code style

**Rule (the user's, Nov 25, 2026): all code in the one true brace style (1TBS), short, concise and easy for a human to read, unless another form is faster; then a comment says why.**

- 1TBS: every opening brace on the same line, functions included; `} else {` on one line; braces on every branch, even one line. 4 spaces, 120 columns. A `.clang-format` (Ocelot's, for C) is the authority and a hook formats each edited file.
- Readable first: small functions doing one thing, early returns instead of deep nesting, plain over clever, names spelled out (`pageCount`, not `pc`).
- **Names** (the user's choice, Nov 25, 2026, as GameEngine and Ocelot): `camelCase` functions and variables, `PascalCase` types, `UPPER_CASE` macros; units as a suffix where not obvious (`timeout_ms`). Linux's own names (system calls, structs, flags) keep Linux's spelling.
- **C23** (Clang): `bool`, `nullptr`, `constexpr`. Errors are return values: 0 or a negative Linux error code (`-ENOMEM`), as Linux's system calls return them.
- Comments say why, never what: one or two lines above a function when its name does not already say it.
- **Modular** (the user's rule, Nov 25, 2026): easy to add features and change things. One folder per system; its header is its whole interface, its state `static` inside its `.c` files; no system reaches into another's insides. Kinds of things that grow (drivers, file systems, system calls, devices) plug in through a table of functions (`const struct BlockDeviceOps`), so adding one is new files plus one registration line. Layers: a folder uses only folders below it (`docs/LAYOUT.md`, checked).
- Structs are filled with designated initializers (`.base = 0`), never by position.

## Decisions

- **Own kernel, from scratch, in C** (the user's choice, Nov 25, 2026). Not a Linux distribution; no Linux code.
- **Monolithic kernel** (the user's choice, Nov 25, 2026): drivers, files and memory inside the kernel; for speed (one trip into the kernel per driver call, not message hops) and because NVIDIA's module expects to live there. Clean interfaces between parts, so each stays testable.
- **Limine boots it first; our own UEFI loader later** (the user's choice, Nov 25, 2026): the kernel depends only on the Limine protocol's hand-over, so the loader can be swapped.
- **uACPI for ACPI's bytecode** (the user's go, Nov 25, 2026; MIT): vendored unmodified in `external/`, pinned and hash-checked; only `src/acpi/` includes it, behind our own small interface, so it can be replaced. Plain ACPI tables (cores, interrupt controllers) are parsed by our own code.
- **make, with Clang and lld** (the user's choice, Nov 25, 2026): two kinds of output (the freestanding kernel, Windows test programs) are two rules; `compile_commands.json` from Clang's `-MJ`. Unlike Ocelot (CMake + Ninja, chosen for one compiler, CMake libraries and size), nothing here needs CMake. Revisit Ninja if a no-op build gets slow.
- **Licence: decided later** (the user's choice, Nov 25, 2026). Private repo, no licence file; an OSI licence is needed before sharing it with NVIDIA's firmware.
- **Speaks Linux's language at both edges** (the user's choice, Nov 25, 2026):
  - toward programs: Linux's system calls (x86-64 numbers and behaviour), `/dev`, `/proc`, `/sys`, so Steam, Proton, Mesa, SDL3 and NVIDIA's user-space driver run unchanged (Managarm, Asterinas do this);
  - toward NVIDIA's open kernel module (MIT): a glue layer answering the Linux kernel functions it calls, as Haiku's port did.
- **Why:** games (Steam, Overwatch through Proton) are a goal; Overwatch's anti-cheat is not in the kernel, so it runs on Linux. Linux's interface is the boundary condition; inside, the design is ours.
- **To check in the research:** that NVIDIA's closed Vulkan driver (DLSS, full speed) runs unchanged on a faithful port of the same release's module; otherwise Mesa's NVK (10-20% slower in new games, Nov 2026).
