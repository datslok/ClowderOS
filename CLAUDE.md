# ClowderOS

An operating system written from scratch, its kernel included, for games, productivity and media; what it is and why: `README.md`. Techy is fine: it is not meant for everyone. Same workflow as the user's GameEngine and Ocelot projects (where they live: `CLAUDE.local.md`, git-ignored).

Current phase and work order: `ROADMAP.md`. Research and the plan: `docs/research/OS_PLAN.md` (phases), `NVIDIA.md` (the GPU path), `STEAM.md` (Steam, Proton, anti-cheat).

## Build and test

From PowerShell, prefix build commands with `$env:PATH = "C:\msys64\ucrt64\bin;C:\msys64\usr\bin;" + $env:PATH;` (MSYS2 is not on the permanent `PATH`). Run from the repo root.

| Command | Does |
|---|---|
| `make` | The kernel `build/kernel.elf` and the Windows test program `build/tests.exe` |
| `make test` | Builds and runs the unit tests |

Tools, versions, flags: `docs/architecture/build.md`.

## Hard rules

1. **IMPORTANT: never any personal information in the repo, so it can go public** (the user's rule, Nov 25, 2026). No names, emails, usernames, local paths (`C:\Users\...`), serial numbers, keys or details of the user's own devices, in files or commit messages. Machine-specific values (the disk allow list's serials) live in git-ignored local files beside a committed example template; local notes go in `CLAUDE.local.md`. Grep the staged diff before each commit.
2. **IMPORTANT: close every QEMU you start, in the same step:** hidden (`-display none`), a serial log, seconds long; never end a turn with one running. Slow runs (Linux's test suites) only when the user asks. How: `drive-qemu` skill (phase 0).
3. **IMPORTANT: the dev PC's disks hold Windows and every project.** The kernel writes only to disks named in the allow list by serial number; everything else is read-only in code, not by convention. The real PC boots only when the user asks, from a USB stick.
4. **IMPORTANT: research before building anything new:** how Linux, the BSDs, Managarm, Asterinas, Haiku and the specs do it, with sources and numbers, saved in `docs/research/` when substantial; explain the plan; build after the user's go. New work goes on `ROADMAP.md` before any code.
5. **Tests first, and each seen to fail:** plant a bug in the code it guards, watch the test catch it, undo the bug (`add-test` skill). Run the suite only before committing finished work. Never `-DNDEBUG` or `-ffast-math`.
6. **Linux's interface to the letter:** system calls, `/dev`, `/proc` and `/sys` behave as Linux's man pages and Linux's tests say, with Linux's numbers and error codes. Where we differ, a comment says why. Linux's code is never copied in, only its behaviour.
7. **Layers:** a `src/` folder includes only from lower layers (`docs/LAYOUT.md`, checked). Includes from the `src` root with the folder, never `../`.
8. **Deterministic for tests:** the kernel reads time only through its clock interface, so tests can use a fake clock.
9. **Settings:** every kernel setting in one named place, set from the kernel's command line.
10. **No duplication:** search before writing; merge near-copies into one function; each tuning value in one named place. Exception: speed (keep the fast form, say why in a comment).
11. **Not by hand:** booting (Limine) and ACPI's bytecode (uACPI), both vendored unmodified in `external/`, pinned and hash-checked. Anything else from outside needs the user's go.
12. **Branches:** one per feature, descriptive commits. Merge into `main` with `--no-ff`, push, delete the branch locally and on GitHub. Commits are authored by the user only.
13. **Build for scale and performance, not ease:** cost grows with what is used, not with what exists; idle costs nothing (no timer ticks on idle cores), so games get the machine. Each plan says what its cost grows with. Measure before optimising.
14. **IMPORTANT: two failed tries, then stop and consult the user:** say what failed and why it might, and suggest research or another approach. Never a third blind attempt.

## Code style

**Rule (the user's, Nov 25, 2026): all code in the one true brace style (1TBS), short, concise and easy for a human to read, unless another form is faster; then a comment says why.**

- 1TBS: every opening brace on the same line, functions included; `} else {` on one line; braces on every branch, even one line. 4 spaces, 120 columns. A `.clang-format` (Ocelot's, for C) is the authority and a hook formats each edited file.
- Readable first: small functions doing one thing, early returns instead of deep nesting, plain over clever, names spelled out (`pageCount`, not `pc`).
- **Names** (the user's choice, Nov 25, 2026, as GameEngine and Ocelot): `camelCase` functions and variables, `PascalCase` types, `UPPER_CASE` macros; units as a suffix where not obvious (`timeout_ms`). Linux's own names (system calls, structs, flags) keep Linux's spelling.
- **C23** (Clang): `bool`, `nullptr`, `constexpr`. Errors are return values: 0 or a negative Linux error code (`-ENOMEM`), as Linux's system calls return them.
- Comments say why, never what: one or two lines above a function when its name does not already say it.
- **Modular** (the user's rule, Nov 25, 2026): easy to add features and change things. One folder per system; its header is its whole interface, its state `static` inside its `.c` files; no system reaches into another's insides. Kinds of things that grow (drivers, file systems, system calls, devices) plug in through a table of functions (`const struct BlockDeviceOps`), so adding one is new files plus one registration line.
- Structs are filled with designated initializers (`.base = 0`), never by position.
- Line endings: LF everywhere, enforced by `.gitattributes`.

## Decisions

- **Own kernel, from scratch, in C** (the user's choice, Nov 25, 2026). Not a Linux distribution; no Linux code.
- **Monolithic kernel** (the user's choice, Nov 25, 2026): drivers, files and memory inside the kernel; for speed (one trip into the kernel per driver call, not message hops) and because NVIDIA's module expects to live there. Clean interfaces between parts, so each stays testable.
- **Limine boots it first; our own UEFI loader later** (the user's choice, Nov 25, 2026): the kernel depends only on the Limine protocol's hand-over, so the loader can be swapped.
- **uACPI for ACPI's bytecode** (the user's go, Nov 25, 2026; MIT): only `src/acpi/` includes it, behind our own small interface, so it can be replaced. Plain ACPI tables (cores, interrupt controllers) are parsed by our own code.
- **make, with Clang and lld** (the user's choice, Nov 25, 2026): two kinds of output (the freestanding kernel, Windows test programs) are two rules; `compile_commands.json` from Clang's `-MJ`. Why not CMake, and when Ninja: `docs/research/OS_PLAN.md`.
- **Licence: decided later** (the user's choice, Nov 25, 2026). Private repo, no licence file; an OSI licence is needed before sharing it with NVIDIA's firmware.
- **Speaks Linux's language at both edges** (the user's choice, Nov 25, 2026):
  - toward programs: Linux's system calls (x86-64 numbers and behaviour), `/dev`, `/proc`, `/sys`, so Steam, Proton, Mesa, SDL3 and NVIDIA's user-space driver run unchanged (Managarm, Asterinas do this);
  - toward NVIDIA's open kernel module (MIT): a glue layer answering the Linux kernel functions it calls, as Haiku's port did.
- **Why:** games (Steam, Overwatch through Proton) are a goal; Overwatch's anti-cheat is not in the kernel, so it runs on Linux. Linux's interface is the boundary condition; inside, the design is ours.
- **To check in the research:** that NVIDIA's closed Vulkan driver (DLSS, full speed) runs unchanged on a faithful port of the same release's module; otherwise Mesa's NVK (10-20% slower in new games, Nov 2026).

## Docs

- **`ROADMAP.md` is the truth for unbuilt work** (the user's rule, Nov 25, 2026). When a step is split into stages, they go on it at once as indented numbered lines under the step (`  - [ ] 1. ...`), so a stopped session can pick up from the roadmap. Each stage's commit ticks or rewrites its line and names the branch.
- Every doc: `docs/INDEX.md`. Where each fact goes, how docs are written, budgets: `.claude/rules/docs.md`.
