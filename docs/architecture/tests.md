# The unit test framework

Covers: `tests/`, `tools/visible_tests.ps1`, `tools/window.py`, `tools/test_window.py`, `.claude/skills/add-test/SKILL.md`

Our own small C framework, after Ocelot's C++ one, built into `build/tests.exe` by `make tests` with the kernel's `src/lib/`, `src/arch/`, `src/boot/`, `src/settings/`, `src/log/`, `src/mm/`, `src/irq/`, `src/acpi/`, `src/time/`, `src/smp/`, `src/mce/`, `src/sched/` and `src/syscall/` but `src/boot/limine.c` and the kernel glue of `smp/`, `mce/`, `sched/` and `syscall/` (no hardware there, so their functions are tested on Windows; `limine.c` holds the requests only a real Limine answers, the glue drives the real cores). `src/arch/`'s assembly is built in too: the tests read the interrupt stubs' bytes, and run the switch between stacks, declared `sysv_abi` so Windows code calls it with the kernel's convention; the `syscall` entry is assembled but never run, and `tests/syscall_test.c` defines the dispatch it calls, which the kernel's glue does in the kernel.

**Fake devices:** Windows programs cannot touch I/O ports, so the test build puts `tests/fake` before `src` on its include path and `tests/fake/arch/io.h` stands in for the kernel's: `tests/fake_ports.c` routes port reads and writes to the device claiming the port. `tests/fake_uart.c` is a 16550 with its registers, divisor latch, loopback, a transmitter busy for a set number of polls, and switches for a missing chip, a broken loopback, a line stuck at one value and a dead transmitter, and bytes received from the line, each with its error bits, which a read of the line status clears as the chip's; `tests/fake_pic.c` two 8259s taking their initialization words in the datasheet's order, an ICW1 clearing the mask, and a count of the delays written to port 0x80; `tests/fake_system_port.h` port 0x61, the PC's system control port B, which the NMI reads for its reason: the value a read gives and each write taken; `tests/fake_pit.h` the PIT's ports 0x40 and 0x43, each write kept in order. Unclaimed ports read `0xFF`, 32-bit reads (`portReadLong`) all ones, as on a PC's bus; the PM timer's calibration is tested on its own simulated machine instead (`tests/tsc_test.c`, `docs/architecture/time.md`). The kernel's code is compiled unchanged. Helpers shared by test files sit beside them: `tests/log_helpers.h`, a log console collecting what it is sent, and `collectFromNow`, which joins it to a log and drops the lines the ring sends a new console first, so a test sees only its own; `tests/screen_helpers.h`, a screen in RAM with padded rows and a marker in every pixel, for the console (`docs/architecture/console.md`); `tests/elf_helpers.h`, a made-up ELF64 file (`docs/architecture/symbols.md`); `tests/stress_helpers.h`, the allocators' stress tests' step count, their pattern in `src/lib/pattern.h`, shared with the kernel's own stress test (`docs/research/STRESS.md`); `tests/page_table_helpers.h`, table pages in a buffer, freed ones handed out again and refused until then; `tests/address_space_helpers.h`, address spaces on those pages, the structs and region records counted, flushes of a page and of the whole TLB counted, those for freed tables with the pages freed by then, the RAM the overcommit guess sees set, random words given and their draws counted, the cores' leave at a space's end counted with what was freed by then, a user byte reached as the kernel reaches it; `tests/elf_program_helpers.h`, a made-up static program with patterned bytes, past its end too (`docs/architecture/exec.md`); `tests/mce_helpers.h`, machine-check banks as a table of MSRs, two cores' local APICs and a TSC, the bank never there and the register whose writes do not stick (`docs/architecture/mce.md`); `tests/thread_helpers.h`, real Windows threads standing in for cores, and waits and joins that give up after 5 s, for the tests of code cores share (`docs/architecture/locks.md`). `tests/fake/arch/interrupt_flag.h` stands in for the kernel's `cli` and `sti`, which a Windows program cannot run: a flag a thread; `tests/fake/arch/preempt_count.h` for the preemption count's `%gs` word, as Windows keeps its own data in GS: a `thread_local`, with `tests/fake_preempt.c` passing the scheduler's two entries on. Both are reached through a call the compiler cannot see into, afresh at each use, as the kernel's `%gs` reads are: the compiler may keep a `thread_local`'s address across a call, and a scheduler test's thread that sleeps on one Windows thread and wakes on another then wrote the first one's count, which hung it; `tests/fake_core.h`, a core for the scheduler's tests: its run queue, idle thread, hooks, clock and kicks, one a Windows thread (`docs/architecture/sched.md`), or a bare queue taken as this thread's core (`fakeCoreUseQueue`); `tests/balance_helpers.h`, eight cores' queues of real threads in a chosen topology for the balance tests, their averages settled or set (`docs/architecture/sched-balance.md`). The test build sees Limine's header too, for the boot tests' made-up hand-overs. How to write a test: the `add-test` skill. The boot tests, which boot the kernel in QEMU, are in `docs/architecture/boot-tests.md`.

| Command | Does |
|---|---|
| `build/tests.exe` | Runs every test; prints each failed test with its messages, then `N tests passed` or `F of N tests failed` |
| `build/tests.exe page slab` | Runs the tests whose names contain `page` or `slab` (case matters) |
| `build/tests.exe --times` | Then lists the 30 slowest tests of this run, with their share of it |
| `powershell -File tools/visible_tests.ps1` | The whole suite (`make test`) in a window the user sees, with the progress bar (`-Arguments "--times"`) |

Exit code 1 on any failure, and when no test matches the names given (a typo, not a pass); 2 when the test program itself breaks (out of memory, a check outside a test).

## Checks

| Check | On failure |
|---|---|
| `CHECK(condition)` | Records `file:line: CHECK(condition) failed`; the test goes on |
| `CHECK_EQUAL(actual, expected)` | Records both values: `... failed: 1 != 2`; the test goes on |
| `REQUIRE`, `REQUIRE_EQUAL` | As above, then stops the test (from a helper too) |

Linux's KUnit makes the same split: `EXPECT` goes on, `ASSERT` stops.

**Values** (`TEST_VALUE`, C's `_Generic` picking by type, as C has no templates):
- Integers of any width and sign are held as sign and magnitude, so `-1` never equals `4294967295` and `INT64_MIN` fits.
- `float` and `double` compare exactly, an integer by its value (`2.0` equals `2`), and print 17 significant digits, enough to tell any two doubles apart (`0.30000000000000004`).
- `bool` prints `true`/`false`; `char` prints quoted (`'\n'`). A bare `'a'` or `1 > 2` is an `int` in C and prints as a number.
- `char *` and `const char *` compare as text (`strcmp`) and print quoted with `\n`, `\t`, `\"`, `\` and `\xHH` escapes, so a stray space shows; a null text prints `(null text)`.
- Anything else that converts to a pointer compares and prints as an address (`0x...`); a type that does not (a struct) does not compile.

## How it works

- **Registration:** `TEST(name)` defines the function and a `[[gnu::constructor]]` function that runs before `main` and adds it to a growing array. C has no self-constructing globals (Ocelot's C++ uses them); Clang's constructor attribute is the plainest stand-in.
- **Order:** constructors across files run in no fixed order, so `main` sorts by file and line: the same order every run.
- **Stopping:** `testRun` calls `setjmp`; a failed `REQUIRE` calls `testStop`, which `longjmp`s back (C has no exceptions; the Unity C framework does the same). The outcome lives in the caller's frame, so what was written before the jump survives it. Runs nest, so framework tests can run bodies meant to fail.
- **Messages** collect per test in a growing text, printed only when the test fails.
- **Files:** `test.h`/`test.c` the framework, `runner.c` the program's `main`, `progress.h`/`progress.c` the bar.
- **Cost:** grows with the tests run; none of it is in the kernel.

## Tests of the framework

`tests/framework_test.c` runs bodies meant to fail through `testRun` and checks what was recorded: passing checks record nothing; a failed `CHECK` goes on, `REQUIRE` stops (also from a helper); integers across signs and widths; text against a copy, with escapes and null; `bool`, `char` and pointers; the name filter.

## The progress bar and the visible run

- **The bar:** a line as each test starts, scrolling: `[######----]  60%  12/20  ~3 s left  pageCountRoundsUp`. Filled by the share of the expected time done; each test is expected to take as long as last run, a new one the mean of the known ones (1 s with none known). The time left is scaled by this run's pace, so a busy machine shows. With no time expected (every test faster than the times file keeps), it fills by the tests done.
- **The times file:** `test_times.txt` beside `tests.exe` (`build/`), a line per test in microseconds (`0.000167 name`), as most tests take less than a millisecond, rewritten each run; tests not run keep their times, so a filtered run loses nothing. A bad line (cut short, edited) is skipped. Names are found by a linear search: a few thousand tests cost milliseconds, so no hash table.
- **Where it draws:** on `CONOUT$`, the window's own screen, not stdout, so the results stay clean in the log. With no window it draws nothing.
- **Past the bar:** `make test` goes on with the checks and the boot tests, which print only to the log, so they too write to `CONOUT$`, through `tools/window.py` (nothing without a window, nothing off Windows): a line as the format and docs checks start, one as the tools' tests start, one as the boot tests start, then a line as each boot ends, in the bar's look: `[#####----]  19%  5/26  boot-xapic-test  passed in 3.1 s` (`qemu_run.py --progress`, the place claimed as each ends, as several run at once). `tools/test_window.py` covers the line, no window and other systems.
- **Its clock:** the C library's (`timespec_get`): timing the run is not the kernel, so rule 8's clock interface does not apply.
- **`tools/visible_tests.ps1`** (Ocelot's): builds `tests.exe`, starts itself in a new window titled "ClowderOS tests" (`-InWindow`), which runs `make test` into `%TEMP%\clowderos_tests.log`. The window closes when all passes; on a failure it shows the log and stays open 10 s or until closed (no key closes it: the window takes the keyboard, so typing elsewhere would). The caller then prints the log and exits with the suite's code; a window closed before the end is a failure.
- **Cores left free:** before anything starts, the runner pins itself to every core but the last 2 (`$freeCores`, the user's choice, Dec 6, 2026), so the user's own programs (a call, a game) always have whole cores. Everything it starts inherits the pin from Windows; it prints the threads it kept (the low-numbered ones, as Windows numbers a core's threads next to each other). Priority stays normal: a lower one lets other programs starve QEMU, and a boot test counting events in real time then fails with no bug (`docs/MISTAKES.md`). A bare `make test` is not pinned.

`tests/progress_test.c` covers reading and writing the times file, bad lines, the expected times, the bar's line at the start, mid-run, past full and with no time expected, the last line, the file's path, and the slowest list with ties.
