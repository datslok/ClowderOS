# Apps in Caracal

ClowderOS's own apps are written in Caracal, the user's own programming language (its own repo), and it is the default for new apps (the user's choice, Dec 1, 2026). The kernel stays C, and so does the compositor until Caracal can call C. Written Dec 1, 2026, before either side has code.

Tags: **[read]** is stated in a source, **[inf]** is our inference, **[unverified]** was recalled or summarised, not read in the source itself.

## What Caracal is

- **Reads like Python, runs like C++** [read, Caracal's README]: ownership memory, no garbage collector, LLVM for the machine code. Files end in `.car`.
- **ClowderOS's native app language** is one of its three jobs, beside games and simulations and quick prototyping [read, Caracal's `docs/DESIGN.md`].
- **No C library underneath:** its standard library makes Linux's system calls directly [read, Caracal's `docs/design/building.md`], as Go does on Linux [unverified]. On Windows the same library sits on the Windows API.

## Why it fits

- **Early:** a static Caracal program needs only system calls, so it runs from phase 4, long before glibc's dynamic loader (phase 8) [inf].
- **Tested twice:** ClowderOS speaks Linux's system calls to the letter, so a Caracal program built for Linux runs here unchanged, and Caracal's own tests on Linux are tests of ClowderOS too [inf].
- **Its own apps prove it:** the settings app, the installer and the file manager are real programs, the best test the language can get [inf].
- **Cost** grows with what an app uses: no C library loaded, no garbage collector running [inf].

## What it needs

- **Windows: Wayland spoken directly.** Programs talk to the compositor over Wayland, on Unix sockets passing file descriptors (`OS_PLAN.md`, "The desktop"). With no C library, Caracal's window library speaks the protocol itself instead of through libwayland [inf].
- **The GPU: calling C.** NVIDIA's Vulkan driver and the Vulkan loader are C shared libraries built against glibc, loaded by glibc's dynamic loader [inf]. A Caracal app drawing with Vulkan needs a way to call C and load those libraries; Go needs cgo for the same [unverified]. To research in Caracal's repo before its standard library's design sets.
- **The compositor stays C** until then: it drives the GPU through NVIDIA's driver (phase 11). It may move to Caracal once calling C works well [inf].

## On the roadmap

- Phase 4's milestone: a Caracal "hello world" beside the static Linux one, once Caracal's compiler has its first program (Caracal's phase 2).
- Phase 10: the research on Caracal calling C, and Caracal apps' windows through Wayland.
- Phase 15: the file manager, the settings app and the installer in Caracal.
