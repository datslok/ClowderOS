# Build log

When each roadmap item was built, why, what was measured, and what was tried and dropped, grouped by phase. Numbers are as measured then.

When a roadmap item is ticked off, add its story here in the same branch (at most 10 bullets a branch).

---

## Planning (Nov 25, 2026)

- Chose our own kernel in C over a Linux distribution, speaking Linux's language at both edges (toward programs, toward NVIDIA's module), so Steam, Proton and NVIDIA's own driver run unchanged; Managarm and Asterinas speak Linux the same way (`docs/research/OS_PLAN.md`). Every choice and its reason: root `CLAUDE.md`, Decisions.
- Monolithic over a microkernel when the user asked which is faster: one trip into the kernel per driver call, and NVIDIA's module expects to live in the kernel.
- The GPU path found to be possible: FreeBSD runs NVIDIA's unmodified Linux Vulkan libraries, version-locked to the kernel module; Haiku ported the module at its `os_*`/`nv_*` seam, but lacks RTX 40 and 50 (`docs/research/NVIDIA.md`).
- Overwatch can work (its anti-cheat is not in the kernel); Riot's Vanguard never will, so it is not pursued (`docs/research/STEAM.md`).
- Runs in QEMU, or on the real PC from a USB stick; never installed. Not a daily driver for a long time, so no dual boot or Secure Boot keys planned yet.
- The workflow is GameEngine's in Ocelot's newer form; gaps found and put on phase 0: the hard rules, the docs rules and skills, CI on GitHub with a QEMU boot test, `compile_commands.json` for VS Code, the docs reminder hook; later the `add-syscall` (phase 4) and `add-driver` (phase 6) skills and a guide chapter per phase.
- The research was split into three files (`OS_PLAN.md`, `NVIDIA.md`, `STEAM.md`) to stay under the 20 KB budget.

## Phase 0: Foundations

### `repo-setup` (Nov 25, 2026)

- The private repo; its first commit is the plan alone, with `.gitignore` already in it so `CLAUDE.local.md` never enters the history.
- `CLAUDE.md` in GameEngine's sections with 14 hard rules. New for an OS: closing every QEMU run in the same step, writing only to allow-listed disks, booting the real PC only when asked; "Linux's interface to the letter" replaces Ocelot's spec rule. 7.9 KB of its 8 KB budget.

### `docs-skeleton` (Nov 25, 2026)

- `docs/LAYOUT.md` written with the planned layers before any code (the user's choice), so the first code lands in the right place; changed as code shows a better order.
- Device cores (`block/`, `input/`, `netdev/`, `sound/`, `drm/`) sit below `drivers/`, so a driver registers with its core through a table of functions and no core includes a driver.
- `.claude/rules/docs.md` and the skills `compact-docs` and `docs-review` from Ocelot; added a home for personal details (never committed), the guide chapter per phase, and layout and privacy checks to the review.

### `toolchain` (Nov 25, 2026)

- Clang 23.1.3 and make 4.4.1 were already in MSYS2; lld 23.1.3 and QEMU 11.1.2 added from MSYS2 (the user's choice over QEMU's Windows installer, itself built with MSYS2). QEMU ships OVMF, so no separate firmware download.
- `-nostdlibinc` keeps the kernel to Clang's own freestanding headers: checked with `-v`, the only include path left is Clang's `lib/clang/23/include`.
- The stub kernel links into a 64-bit ELF with its entry at `0xffffffff80000000` and one read-execute program header (`readelf`); a no-op `make` takes about 30 ms.
- Files are found by a recursive `wildcard` in make, not `find`, which from PowerShell can resolve to Windows' own `find.exe`.
- One `-O2 -g` build for now; a separate debug build waits until the debugger needs it.
- CLAUDE.md's make decision now links to `OS_PLAN.md` for why not CMake and when Ninja (the reasons already live there), making room for the build commands under the 8 KB budget.

### `compact-claude-md` (Nov 25, 2026)

- CLAUDE.md was at 8,179 of its 8,192 bytes. The code style moved, word for word, to `.claude/rules/code-style.md`, which loads only when code is touched; CLAUDE.md keeps the one-line rule and a link (6,731 bytes now).

### `compile-commands` (Nov 25, 2026)

- `-MJ` fragments joined by one `sed` in make (no script): `[` before the first line, the last line's trailing comma swapped for `]`. Checked: the result parses as JSON; keeping the last comma fails to parse.
- One file for both outputs, so each file gets its own flags (the kernel's freestanding ones, the tests' Windows ones).
- VS Code's Microsoft C/C++ extension reads it only when told: `.vscode/settings.json` (committed, `${workspaceFolder}` only, no local paths).

### `clang-format` (Nov 25, 2026)

- `.clang-format`, `tools/format_check.py` and the format hook ported from Ocelot, for `.c`/`.h` instead of C++; Ocelot's template and `public:` lines dropped.
- `PointerAlignment: Right` (`char *name`), the user's choice, against GameEngine's and Ocelot's `Left`: those are C++, where `Type* p` matches `Type& r` and Stroustrup's style; in C the star binds to the name (`char *a, b`), as Linux and the BSDs write it.
- Seen to fail: matching only `.c` failed 2 format-check tests and the hook test; `Left` failed the hook test.
- `make test` now also runs each `tools/**/test_*.py`, so a broken check or hook fails the suite.

### `test-framework` (Nov 25, 2026)

- Ocelot's C++ framework rebuilt in C: a `[[gnu::constructor]]` registers each test (C has no self-constructing globals), `setjmp`/`longjmp` stops a test on `REQUIRE` (no exceptions), `_Generic` picks how a value compares and prints (no templates).
- Integers held as sign and magnitude rather than converted to one type: any mix of signs and widths compares by value, `INT64_MIN` included.
- Seen to fail: five planted bugs in the framework (sign ignored, text compared as addresses, no escapes, filter ignored, `REQUIRE` not stopping) each failed its test. A count in a test was wrong at first (5 failures, not 4): the test was fixed, not the framework.
- The planted-bug script first ran `make` from Windows' Python, crashed and left a bug in place; caught and undone by hand, then redone from bash with each file restored whatever happens.

### `drop-ci` (Nov 25, 2026)

- CI on GitHub dropped from phase 0 (the user's choice): the suite, the checks and the QEMU boot test run locally, before each commit.

### `visible-tests` (Nov 25, 2026)

- `tools/visible_tests.ps1` and the progress bar ported from Ocelot: the bar in C (`tests/progress.c`), `main` moved to `tests/runner.c`; the window runs `make test`, so the suite's list lives only in the makefile (Ocelot's script lists its Python checks itself); one build, so no `-Build`. The format check joined `make test`.
- `CHECK_EQUAL` gained `float` and `double` (the bar's tests compare times): exact, an integer by value, 17 digits printed.
- Seen to fail: seven planted bugs (no mean for new tests, pace ignored, share not clamped, infinite times trusted, ties not stable, reals printed short, reals never equal integers) each failed its test. Two first broke the build (`-Werror`, an unused variable) and were replanted so they compile.
- A stale `tests.exe` cost a detour: `make | grep -m5 error` stopped grep at 5 lines (every compile line holds `-Werror`), which killed make before it linked. Build output is now read whole.
- The window opened, ran the suite (22 C tests, the format check, 11 Python tests) and closed with code 0. The failure path (window held 60 s) was not run.

### `docs-check` (Nov 25, 2026)

- `tools/docs_check.py` and its tests ported from Ocelot for C (`.c`, `.S`, `.ld`; `Makefile`; `external/` skipped). Ocelot's OS-headers check became the vendored-headers check: Limine's header only in `src/boot/`, uACPI's only in `src/acpi/`, two CLAUDE.md rules nothing checked before.
- Three changes for an OS, each with a test seen to fail first: a leading `/` is the system's path (`/proc`), not the repo's; LAYOUT's planned folders count with `src/` in front too; `external/` is planned until the Limine step.
- Its first run on the repo found 13 real problems, fixed without dropping a fact: two rule lines past 400 characters (split), the guide doc named but missing (`docs/OS_GUIDE.md` created with its purpose), system headers and the OVMF path written as if in the repo, the stub kernel and the check on no `Covers:` line, an INDEX line repeating CLAUDE.md, and a no-op `make` timing kept both in `build.md` and here (now only here).
- Seen to fail: ten planted bugs, one per check, each failed its test.
- Escapes in shell-fed Python edit scripts failed twice (`\n` arrived as a real newline); text edits now go through the Edit tool, plant scripts through a written file.

### `whisker-name` (Nov 25, 2026)

- The kernel is named Whisker (the user's choice): README and CLAUDE.md name it, and the boot file is `build/whisker.elf`, as Linux's is `vmlinuz`. Code names (`kernelMain`, `KERNEL_CFLAGS`, `make kernel`) stay generic, where "kernel" reads clearer.

### `claude-hooks` (Nov 25, 2026)

- Ocelot's commands, build-files and leftover-copies hooks ported: builders are make, Clang, GCC and the linkers; the build file is the `Makefile`; slow targets are Linux's suites (`ltp`, `kselftest`, `gvisor`), named before they exist so the guard is ready.
- Leftover browser copies became leftover QEMU: Claude's QEMUs carry `-name claude` or `claude-<what>`, the way Ocelot's copies carried `--pipe claude`, so the user's and other projects' QEMUs are never touched.
- New: a `qemu-system-*` started by hand without `-display none`, or without Claude's name, is blocked (rule 2).
- The docs reminders before a commit (vanished facts, code whose doc did not change) stay for the docs-hooks step.
- Checked on a real QEMU: started hidden with `-name claude-hooktest`, the Stop check blocked with its process id; after closing it, it passed. Ten planted bugs, one per check, each failed its test.

### `privacy-check` (Nov 25, 2026)

- Ocelot's `personal_check.py`, its tests and its two git hooks ported almost as they are; the private list is `~/.clowderos-private.txt`, outside the repo.
- Git hooks, not Claude Code hooks: they guard every commit, the user's too. Each clone turns them on once with `git config core.hooksPath tools/githooks`.
- Serial numbers go on the private list, not a pattern: a serial looks like many harmless hex names and hashes.
- Seen to fail: four planted bugs (emails unfiltered, the private list ignored, line numbers frozen, message comments checked), each failed its test.

### `docs-hooks` (Nov 25, 2026)

- Ocelot's two commit reminders ported into the `commands` check unchanged: facts gone from every doc, and changed code whose architecture file did not change. Its `Hz` unit already fits the monitors' 240 Hz.
- Reminders, never blocks: a number retuned on purpose vanishes too, and most commits change nothing a doc describes.
- New: a test that only a commit is reminded, with `commit_reminders` stubbed, since the real one reads this repo's state.
- Seen to fail: six planted bugs (records keeping current facts, bare digits as facts, the shortest prefix, every doc stale, no limit, the wrong git command), each failed its test.
- Its first live run, on this branch, named `docs/architecture/hooks.md` as not yet changed: true until this entry's doc edits.

### `limine` (Nov 25, 2026)

- Limine moved back to GitHub (Codeberg's copy archived Apr 2026); since v12 its ready-built files come as a release download, `limine-binary.tar.xz`, not a `-binary` branch. Pinned: 12.11.1, the latest (Nov 21, 2026).
- `limine.h` taken from the same release's source archive, not the protocol repo (no tags there), so header and loader match.
- Both archives' signatures checked good with key `05D29860D0A0668AAEFB9D691F3C021BECA23821`. `gpg --verify` hung on Windows waiting for its agent; `gpgv` with an exported key file needs none and worked.
- UEFI only (the user's yes): `BOOTX64.EFI` alone, no BIOS files, `limine bios-install` or `xorriso`. Files committed, not fetched per build (the user's yes).
- `3RDPARTY.md` carries five authors' emails in their licence notices; the privacy check now looks in `external/` for the private list only (the user's choice).
- QEMU booting `fat:build/boot` failed twice with "Block node is read-only": q35's IDE disk refuses a read-only backing (QEMU's qemu-block list, 2021). A virtio-blk disk takes it: OVMF starts Limine, Limine loads `whisker.elf`; with a planted bad path Limine panics in the serial log instead, so the quiet run is the kernel halting.
- Seen to fail: five planted bugs in the fetch script (archive hash unchecked, writes before checking, extra files allowed, line endings changed, file hash unchecked) and two in the privacy check's `external/` rule, each failed its test.

### `qemu-runner` (Nov 25, 2026)

- `isa-debug-exit` at QEMU's default port `0x501`, two bytes (QEMU 11.1.2's `-device isa-debug-exit,help` agrees with the source). Pass `0x10` and fail `0x20` follow Asterinas's OSDK, which also never decodes QEMU's own status 1; the plan's `0x11` for fail was dropped for that precedent.
- Managarm's `virt-test` turned out to test its own hypervisor, not run QEMU, so it gave no precedent here.
- Connecting to QMP before QEMU listened took 2 s on Windows: a port nobody listens on is answered only after retries, up to the connect timeout. Tries of 0.1 s fixed it (a kernel exit is now reported at once).
- The format check's "on PATH, else MSYS2" finder moved to `tools/msys.py`, shared with the runner (rule 10).
- Checked on the real QEMU: the stub kernel booted through the runner, timed out at 5 s (5.2 s in all), the screendump gave a black 1280x800 PNG with `-display none`, the serial log showed Limine loading `whisker.elf`, and no QEMU was left.
- Seen to fail: nine planted bugs (no kill, no screendump, wrong decoding, quit's closed connection, events not skipped, shown QEMU, writable folder, status 1 decoded, odd names), each failed its test.

### `boot-test` (Nov 25, 2026)

- The pass code is written only with `test-exit` on the kernel's command line, which only `build/boot-test/`'s `limine.conf` sets: on a real PC, port `0x501` may be another device's (the user's yes). One kernel for both, so the test boots the file we ship.
- Limine's requests needed `KEEP` in the linker script: with `--gc-sections` and nothing referring to them, they would be dropped and Limine would answer nothing.
- The test program now builds `src/lib/` too, so the kernel's hardware-free functions are unit-tested on Windows; `commandLineHas` is the first.
- `make boot-test` takes about 2.0 s, build included, so it runs in every `make test`.
- Seen to fail: three planted bugs in `commandLineHas` (one hung in an endless loop, killed), and in the kernel: `KEEP` dropped and the response ignored (both timed out), the wrong code (`kernel code 0x11`), a port outside the device (timed out). A write to `0x502` still passed: the device's default range is two bytes, `0x501` and `0x502`.
- The normal boot folder, without the switch, still times out: nothing is written there.

### `phase0-docs-review` (Nov 25, 2026)

- Phase 0 cut on the roadmap to its milestone and its 14 branch names; status: built, the user's check and the guide chapter remain.
- Stale "once built" and "(phase 0)" wording removed from the docs rules, the compact-docs skill and `docs/LAYOUT.md`; README's status ("no code yet") rewritten; CLAUDE.md's `make` row names the boot folder, and rule 1 names the privacy hooks.
- The hooks doc's "about 50 ms" per hook call was never measured (copied from Ocelot); measured here: 111 to 123 ms over five runs of the `commands` check (one Python start). The doc now says "one Python start", the number lives here.
- The report's 26 warnings: dates on the user's recorded choices (allowed), and names it takes for code but are not ours: style words (`camelCase`, `PascalCase`, `UPPER_CASE`), examples (`pageCount`, `timeout_ms`), C's `INT64_MIN` and Limine's `PANIC`. Left as they are.
- Privacy: no personal detail in tracked files or commit messages; the target hardware (the 7800X3D, the RTL8125) is named as what the project targets.

### `os-guide-phase0` (Nov 25, 2026)

- `docs/OS_GUIDE.md`'s chapter 0, in the user's voice (essence first, "why" down to the hardware, reason before label, origins of jargon): what an OS and a kernel are, building freestanding on Windows, firmware to Limine to Whisker, Limine's requests and the linker that would drop them, QEMU as the laboratory, `isa-debug-exit`'s 2v + 1, tests calibrated by planted faults, fingerprints and signatures.

### `readme-update` (Nov 25, 2026)

- README: Python added to the requirements (every tool needs it), the status no longer says "done" before the owner's check, the USB stick marked as later, the OS guide linked, and a "Build and run" table with the four commands a reader needs.

### `fix-reminder-test` (Nov 25, 2026)

- The user's `make test` on `main` failed: `test_only_a_commit_is_reminded` fed `check_commands` a real `git commit`, and on `main` the branch check (rule 12) blocked it before the reminder. Every suite run of Claude's had been on a feature branch. The test now stands in for `git` (a feature branch, no merge); set to `main`, it fails as the user's run did. Afterwards `make test` passed on `main`.

## Phase 1: Boot and screen

### `docs-check-status` (Nov 25, 2026)

- Docs checks stage 1: README's `**Status:**` line names the same phase as the roadmap's. Each line names the phase done and the one begun, so the highest phase number counts; either file without a status line naming a phase is a problem too.
- Seen to fail: four planted bugs (the first phase taken, never a mismatch, a missing status passing, the check left out of the whole run), each failed a test.

### `docs-check-make-targets` (Nov 25, 2026)

- Docs checks stage 2: every `make` command in a current doc's code spans and fenced blocks names a target of the makefile (its rule lines and `.PHONY` line). Fenced blocks are read here, unlike the other checks: a command written in a skill's block must still run. The real repo passed on the first run.
- The first version read the makefile's `-include` line as a rule and missed the `.PHONY` names; a test now checks the parsed target list directly.
- Seen to fail: eight planted bugs, one per part (`-include` as a rule, `.PHONY` ignored, variable targets kept, fenced blocks skipped, flags as targets, never a problem, left out of the whole run, history docs read), each failed a test.

### `docs-check-links` (Nov 25, 2026)

- Docs checks stage 3: every Markdown link to a repo file, in every doc, points to one that exists, found as GitHub finds it (from the doc's folder, `/` for the root) and in the exact case, since Windows forgives `os_guide.md` and GitHub does not. A link out of the repo is a problem too. The repo's nine links all passed.
- Seen to fail: ten planted bugs (anchors kept, `%20` not decoded, found from the root, case ignored, out of the repo allowed, web links (`https:`, `ftp:`) checked, code read, references skipped, `<>` kept, left out of the whole run), each failed a test.
- The plant script now restores the file in a `finally`: a plant that did not apply had stopped it with a plant still in.

### `docs-check-done-phases` (Nov 25, 2026)

- Docs checks stage 4, the last: current docs and code name no done phase (its roadmap heading ends in `(done)`) in brackets, and future wording ("once built", "until it exists") must name a phase still ahead, so this check finds it when that phase is done. Code is read too: a stub's comment once said "(phase 0)". The repo passed on the first run.
- Its first run flagged its own doc's examples; code spans are now skipped, as in the other checks.
- The list of code files became one function, shared with the report's list of names.
- Seen to fail: twelve planted bugs. Two were missed at first (a capital "Phase", future wording about a done phase out of brackets), which showed gaps in the tests; a test for each now catches them.
- The plant script is now a written file with raw strings: generated through the shell, its escapes broke.

### `roadmap-keep-ticks` (Nov 25, 2026)

- The user wants to see what was checked off: phase 0's fourteen ticked lines are back on the roadmap (from `d1cb986`'s parent), and the docs-review skill now keeps a finished phase's ticked lines instead of cutting them to the branch names.
- The heading now carries its dates, as GameEngine's do (`(done, Nov 25 2026)`); the done-phases check found a done phase only by `(done)` exactly, so a dated heading was added to its test (seen to fail) and the pattern widened.

### `boot-handover-copy` (Nov 25, 2026)

- Hand-over stage 1 (`docs/research/BOOT.md`): the memory map, the direct map's offset, the kernel's addresses, the first framebuffer and the command line are copied into our own `struct BootInfo` at once, since Limine's answers sit in memory the kernel reuses later. The command line was a pointer into that memory before.
- Split in two so the copy is tested on Windows: `limine.c` holds the requests, `limine_copy.c` copies made-up or real answers. The test build now includes `src/boot/` but `limine.c`, and sees Limine's header.
- A memory map past 512 entries or a command line past 2048 bytes (Linux's on x86) stops the boot rather than losing entries or settings; no framebuffer is no error. `src/lib/errno.h` holds Linux's error numbers, three so far.
- `BootInfo` is about 14 KB, kept static: Limine promises only a 64 KB stack. The kernel still links with no `memcpy`, so Clang turned none of the copies into a call.
- Seen to fail: the tests against a stub, then twelve planted bugs. One was missed at first: a colour shift left uncopied, as the fake screen's blue shift was 0; the fake's colours now sit at bits 24, 16 and 8, so no field is 0 by chance.
- The boot test passes: a real Limine 12 hand-over in QEMU copies whole.

### `boot-check-memory-map` (Nov 25, 2026)

- Hand-over stage 2: `bootCheck` drops empty memory map entries, then checks Limine's promises: sorted, nothing past the top of the address space, usable and loader-reclaimable entries whole pages and overlapping nothing, some usable memory. One pass, keeping the furthest end so far. QEMU's real map passes.
- The copy calls it last, so no caller gets an unchecked hand-over, and a made-up hand-over tests the wiring.
- `PAGE_SIZE` got its one home, `src/arch/page.h`; `-EINVAL` and `-ENOMEM` joined `src/lib/errno.h`.
- Stage 1's map-roof test handed over 512 entries with only 3 set, the rest zeros or other tests' leftovers, which the checks refused; it now fills all 512 with valid pages.
- Seen to fail: the tests against a stub, then sixteen planted bugs. One was missed at first: the unsorted test's map also overlapped, so the overlap check caught it; an out-of-order map with no overlap now tests the order alone. Three plants first left a variable unused, which `-Werror` refused; rewritten to keep it used.

### `boot-check-addresses` (Nov 25, 2026)

- Hand-over stage 3: the kernel at its link address, its physical base on a page and inside a kernel region (else its own pages could be handed out as free memory), the direct map's offset in the top half and on a page. Each check its own function; `bootCheck` runs all three. `-EFAULT` joined `src/lib/errno.h`.
- The link address had one home, the linker script; the check needed it too. Now the Makefile's `KERNEL_VIRTUAL_BASE` feeds the linker (`--defsym`) and both builds (`-D`); the kernel's load addresses were checked unchanged with `readelf`.
- Two stage 1 tests' made-up maps had no kernel region at the kernel's address; each now has one.
- Seen to fail: the tests against stubs, then eleven planted bugs, all caught at once. QEMU's real hand-over passes.

### `roadmap-like-gameengine` (Nov 25, 2026)

- The roadmap laid out as GameEngine's, at the user's ask: each phase's `**Milestone:**` at its end, ticked with ✔ once met (what was built in brackets after it), the current phase marked `← current`, finished phases keeping every ticked step. The docs-review skill says the same.
- The phase 0 review had misread the skill's old "cut the finished phase to its milestone and its branch names" as dropping the steps; GameEngine's roadmap shows the steps stay.

### `boot-check-framebuffer` (Nov 25, 2026)

- Hand-over stage 4, the last: a screen the console cannot draw on is dropped, not a stop. RGB at 32 bits, an address, a width and height, each colour 1 to 8 bits inside the pixel, rows at least `width * 4`; sized `pitch * height`, each product and its end checked before computed. The step is done.
- The copy now names the pixel layout ours (`BOOT_PIXELS_RGB` or `_OTHER`), so no Limine number leaves `boot/`.
- The boot test now passes only if the screen was kept: with the screen optional, it could not tell a check refusing QEMU's good screen. A too-strict check planted (7 bits a colour) made it time out; restored, it passes.
- Seen to fail: the tests against a stub, then eighteen planted bugs. Two were missed at first: the wrapped size test's product (height 2^52) was still too big to fit, so the end check caught it (now 2^54, which wraps to 0); and no test had padded rows near the top of memory, so sizing by width passed (one does now).

### `logging-research` (Nov 26, 2026)

- Researched logging and panics in Linux, FreeBSD, Haiku, Managarm and Asterinas (`docs/research/LOGGING.md`); the step split into four stages on the roadmap.
- The panic draws a cat pushing the kernel off a table (the user's idea): ASCII over serial in this step, pixel art on screen with the console, an animated one later.
- Call stacks print raw addresses for now (the user's go): LLVM's symbol tools are not installed with MSYS2's Clang. Names in a table linked into the kernel go on phase 1 before the first real-PC boot.

### `log-format` (Nov 26, 2026)

- Logging stage 1: our own `printf` in `lib/` (`formatText`), C's rules for `d i u o x X c s p %`, the flags `- 0 # +` and space, width and precision (also `*`), `hh h l ll z`; `%p` as Linux's `%px`. Flags `+` and space and the precision were added past the plan's subset under rule 13 (capability, not ease).
- Bounded as `vsnprintf`: always ended, the needed length returned; padding past the buffer counted, not written, so a huge `*` width costs nothing; widths stop growing at `INT32_MAX`.
- The kernel's object has no undefined symbols (`nm -u`): Clang emitted no `memset` or `memcpy` calls.
- Seen to fail: the tests against a stub, then 29 planted bugs. Missed at first: a width too long to count, octal's `#` with a precision, a string read one byte past its precision (now a test with an address that crashes if read); fixed by three checks. One plant was the same code (clamping a negative `*` precision to -1), so the clamp went. `-value` for the most negative number is undefined behaviour no test on this machine can see; the code negates as unsigned.

### `log-serial` (Nov 26, 2026)

- Logging stage 2: the 16550 serial port in `src/log/serial.c`, COM1 at 115200 started first in `kernelMain`; Linux's earlyprintk's order and bounded wait, the OSDev wiki's FIFO setting and loopback check.
- The loopback check sends two opposite patterns (`0xAE`, `0x51`), so a line stuck at one value fails as well as an empty bus (`0xFF`). A transmitter that stays busy for `0xFFFF` polls turns the port off: Linux then writes anyway and pays the wait on every byte.
- A port is a `struct SerialPort`, not hidden state, so COM2 can come later and each test starts fresh.
- The unit tests reach the driver through a fake 16550: `tests/fake` comes before `src` on the test build's include path, so its `arch/io.h` replaces the kernel's and the driver compiles unchanged.
- The boot test now needs the serial port started and `--expect "Whisker: serial port up"` in QEMU's serial log, a new runner option, so the port is checked on QEMU's real 16550 too.
- Seen to fail: the tests against a stub, then 19 planted bugs in the driver, a kernel not writing its line (the boot test: `serial text missing`) and a runner ignoring `--expect`. Missed at first: skipping "interrupts off", since the fake started with them off; the test now starts with them on, as firmware may leave them.
- The roadmap's stage 2 line, written through the shell in `logging-research`, held a real carriage return and line break where `\r` and `\n` were meant; rewritten whole (the docs check did not catch it: a line ending in a backtick is valid Markdown).

### `log-levels` (Nov 26, 2026)

- Logging stage 3: Linux's eight levels with its numbers and console levels (7, quiet 4, debug 10), filtered when printed, not kept; Linux's `[    0.000000] ` prefix and a per-file `LOG_PREFIX`, as `pr_fmt`.
- The ring (`src/log/buffer.c`): 64 KiB of records end to end, an 11-byte header each, the oldest dropped when full; readers keep a cursor, so a console added later replays the boot, as Linux's `CON_PRINTBUFFER`.
- The log is a `struct Log`, the kernel's set up statically, so logging works before any console and tests make their own small ones.
- Time through a `clock_ns` hook, empty until phase 3's clock (rule 8): lines show 0, as Linux's first lines do.
- A console that logs while writing (an interrupt handler, later) neither recurses nor splits a line: the pass over the consoles repeats until no line was added; a console lapped by the ring prints `** N log lines dropped **`, as Linux's.
- Boot stops print why: each failing check records a plain-words reason (`bootRefuse`), as an error code is too coarse (`-EFAULT` covers four checks); a dropped screen logs its reason as a warning. Seen in QEMU with a check broken on purpose: `boot: hand-over refused: no usable memory (error -12)`.
- The boot test now expects the log's own lines (`BOOT_TEST_EXPECT`), so the prefix and the console are checked on QEMU's serial port; QEMU logs 33 memory regions, 204 MiB usable, a 1280x800 screen.
- Seen to fail: the log and ring tests against stubs, then 45 planted bugs. Missed at first, each now tested: a ring overfilled by one byte (it overwrites the oldest record's time), a missing re-entry guard (the test console logged only between lines), the repeated pass (matters only for consoles before the one logging), a console added twice (loops the list), the dropped-lines notice. The reasons were written before their tests; planted wrong reasons showed the tests catch them.
