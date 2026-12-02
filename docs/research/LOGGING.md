# Logging and panics

How the kernel should write its log over the serial port and what it should do on a panic, from how Linux, FreeBSD, Haiku, Managarm and Asterinas do it. Written Nov 26, 2026, before the code; the plan for phase 1's logging step.

Tags: **[read]** is stated in a source, **[inf]** is our inference, **[unverified]** was recalled, not read in the source itself.

## Sources

- Linux (github.com/torvalds/linux): `include/linux/kern_levels.h`, `include/linux/printk.h`, `init/Kconfig`, `kernel/panic.c`, `arch/x86/kernel/early_printk.c`, `arch/x86/kernel/dumpstack.c`, `arch/x86/kernel/unwind_frame.c`, `scripts/kallsyms.c`, `scripts/link-vmlinux.sh`, `kernel/printk/printk_ringbuffer.c`; docs.kernel.org `core-api/printk-formats.html`, `arch/x86/orc-unwinder.html`.
- FreeBSD (github.com/freebsd/freebsd-src): `sys/sys/msgbuf.h`, `sys/sys/syslog.h`, `sys/kern/kern_shutdown.c`, `sys/kern/subr_prf.c`.
- Haiku (github.com/haiku/haiku): `src/system/kernel/debug/debug.cpp`, `src/system/kernel/arch/x86/arch_debug.cpp`.
- Managarm (github.com/managarm/managarm): `kernel/thor/generic/thor-internal/debug.hpp`, `kernel/thor/generic/debug.cpp`.
- Asterinas (github.com/asterinas/asterinas): `ostd/src/panic.rs`, `ostd/src/log/mod.rs`; its book's kernel-parameters page.
- The OSDev wiki, "Serial Ports" (wiki.osdev.org/Serial_Ports).

## Log levels

| Kernel | Levels | Filter |
|---|---|---|
| Linux | 8: `EMERG` 0, `ALERT` 1, `CRIT` 2, `ERR` 3, `WARNING` 4, `NOTICE` 5, `INFO` 6, `DEBUG` 7; written as `"\001" "3"` before the format [read] | A line prints when `level < console_loglevel`, default 7; `quiet` sets 4, `debug` 10, `loglevel=N` sets N, `ignore_loglevel` prints all [read]. A line with no level gets 4 [unverified] |
| FreeBSD | `printf` has none; `log()` takes syslog's 0-7, kept as a `<pri>` prefix in the buffer [read] | Mostly one flag, `bootverbose` (`boot -v`) [read] |
| Haiku | None per call; all kernel lines are `LOG_DEBUG` [read] | Output on or off as a whole; per-file `TRACE` macros at compile time [read] |
| Managarm | Linux's eight, "see RFC 5424" [read] | Five loggers; critical and panic lines sent first [read] |
| Asterinas | Linux's eight plus `off`, from `ostd.log_level=` [read] | A runtime maximum level [read] |

Every record goes into the buffer; the level filters only what is printed, so a later reader (Linux's `dmesg`) still sees the debug lines [read].

## Line format

- **Linux:** `[%5lu.%06lu] `, seconds and microseconds since boot, so `[    0.000000]`; then the file's `pr_fmt` prefix, such as `"e1000: "` [read].
- **Before a clock exists:** Linux's x86 clock counts jiffies until the TSC is calibrated, so the first lines all show 0 [unverified]. FreeBSD prints no time at all [read].
- **For us:** the time comes from the clock interface (rule 8), which arrives in phase 3; until then the field is 0, as Linux's first lines are [inf].

## The log buffer

| Kernel | Size | Kept before a console exists |
|---|---|---|
| Linux | Static `__log_buf` in `.bss`, `1 << CONFIG_LOG_BUF_SHIFT`; shift 12-25, default 17 (128 KiB); +4 KiB a core past a threshold; `log_buf_len=` swaps in a bigger one [read] | A console registered with `CON_PRINTBUFFER` replays from the oldest record held; boot consoles go away when the real one arrives unless `keep_bootcon` [read] |
| FreeBSD | `msgbuf`, 96 KiB (`32768 * 3`), with a magic `0x063062` and a checksum so a warm reboot keeps the last boot's log; positions are sequence numbers [read] | The same buffer [read] |
| Haiku | 64 KiB, set by `syslog_buffer_size`, at most 256 KiB [read] | |
| Managarm | Ring buffers with a header per record [read] | A sink enabled later renders the earlier records (`flushLogHandler`) [read] |

## Formatting

- **All five write their own formatter** [read]: Linux `lib/vsprintf.c`, FreeBSD `kvprintf()` (with its own `%b` bit fields and `%D` hex dump), Haiku its own `vsnprintf`, Managarm frigg, Asterinas Rust's `core::fmt`. None prints floats [read].
- **The usual subset:** `%d %i %u %x %X %o %c %s %p %%`; the modifiers `l ll z h hh`; the flags `0 - #`, a width, a precision, `*` [read].
- **Linux's `%p`:** plain `%p` prints a hash of the address (siphash, a boot-random key; `(ptrval)` before the key exists), `%px` the raw address, `%pS` a symbol with offset and size (`versatile_init+0x0/0x110`), `%pB` the same adjusted for return addresses [read]. Hashing guards against leaking addresses to programs; a serial log needs none, so ours prints raw hex [inf].

## The serial port (16550)

- **Registers from the base:** data and divisor low at +0, interrupt enable and divisor high at +1, FIFO control at +2, line control at +3 (bit 7 is the divisor latch), modem control at +4, line status at +5, scratch at +7 [read]. COM1 is at `0x3F8` [read].
- **Speed:** divisor = 115200 / baud, so 115200 baud is divisor 1 [read].
- **Linux's earlyprintk:** line control `0x03` (8 data bits, no parity, 1 stop bit), no interrupts, FIFOs off, modem control `0x03`, then the divisor [unverified order]. Each byte waits for line status bit 5 ("transmit holding register empty"), at most `0xffff` polls, so a dead port cannot hang the kernel; `\r` goes before each `\n` [read].
- **Linux's newer `earlycon`:** the same loop; with no speed given it keeps the firmware's settings [read].
- **The OSDev sequence:** interrupts off; divisor latch on; divisor 1; `0x03`; FIFO control `0xC7` (on, both cleared, 14-byte trigger); modem control `0x0B`; then loopback (`0x1E`), write `0xAE` and read it back, else no port; then `0x0F` [read].
- **A missing port:** reads of an empty ISA port give `0xFF`; the scratch register or the loopback test finds it; Linux's `autoconfig()` tests both [unverified].
- **QEMU:** its 16550 ignores the speed and is ready at once, so polling is cheap there [read].

## Panics

**Linux's `vpanic()`, in order** [read]:
1. Clear `panic_on_warn`, so a warning on the way cannot panic again.
2. Interrupts and preemption off.
3. Claim the atomic `panic_cpu`; a second core arriving stops itself; the same core panicking again goes on.
4. `console_verbose()` and `bust_spinlocks(1)`: print everything, ignore the console's lock.
5. Format into a static buffer; print `Kernel panic - not syncing: <message>`.
6. `dump_stack()`.
7. The debugger hooks, then an optional crash kernel.
8. Stop the other cores: an interrupt to each, up to 1 s, then an NMI [unverified].
9. Panic notifiers; dump the log to persistent storage.
10. Flush the consoles, ignoring their lock.
11. `panic=N`: above 0, count down in 100 ms steps and reboot; below 0, reboot at once; 0, wait forever.
12. `---[ end Kernel panic - not syncing: <message> ]---`, then loop forever, blinking the keyboard's lights.

**Oops versus panic:** an oops (`die()`) prints `Oops: ...: [#N]`, the registers and the call trace, then kills only the current program, unless it came in an interrupt or `panic_on_oops` is set. `BUG()` is a `ud2` instruction plus a table entry giving file and line [read]. Without programs yet, every fault is a panic for us [inf].

**The others** [read]:
- **FreeBSD:** stops the other cores first; the first panic formats into a static 256-byte buffer and prints `panic: <message>`, a nested one prints its message raw; then `cpuid`, `time`, a backtrace if asked, and a reboot after `kern.panic_reboot_wait_time` (15 s). A null message prints `<no panic string!>`.
- **Haiku:** interrupts off, then its kernel debugger with `PANIC: `; an atomic counter knows which core is inside; other cores are halted, waiting at most 1 s "to avoid hanging when other CPU(s) are stuck".
- **Managarm:** a lock, a stack trace when built with frame pointers, then interrupts off and a halt loop.
- **Asterinas:** a per-core "in panic" flag; a panic inside the panic prints "The panic handler panicked" and aborts; otherwise the message, a backtrace, and a power-off with a failure code so QEMU exits.

## Call stacks

- **Frame pointers:** compiled with `-fno-omit-frame-pointer -mno-omit-leaf-frame-pointer`, each frame holds the caller's `rbp` at `[rbp]` and the return address at `[rbp+8]` [read]. Stop at a zero `rbp` (the entry code sets it), a misaligned one, one outside the stack, one not above the last, or a maximum depth [read]. Linux's frame unwinder checks each frame against the stack's bounds [read].
- **Linux's ORC:** its x86-64 default since 4.14, because frame pointers grow the kernel's code by about 3.2% and slow some workloads by 5-10%; its tables cost 2-4 MB, and it is about 20× faster than a DWARF unwinder [read].
- **Who uses what:** FreeBSD, Haiku and Managarm walk frame pointers [read; FreeBSD's flags unverified]; FreeBSD keeps at most 18 frames in a saved stack [unverified]. Asterinas unwinds DWARF's `.eh_frame` [read]. Linux prints every frame and marks the unconfirmed ones `? ` [read].
- **For us:** frame pointers, about 20 lines and no tables; at most 32 frames [inf]. The 3% cost is measured before phase 16 decides whether to keep them [inf].

## Addresses to function names

Researched again Nov 26, 2026, for the phase 1 step, in Linux's `scripts/link-vmlinux.sh`, `scripts/kallsyms.c`, `kernel/kallsyms.c`, `init/Kconfig` and `Documentation/core-api/printk-formats.rst`; FreeBSD's `sys/kern/link_elf.c`, `kern_linker.c` and `subr_stack.c`; Haiku's `src/system/kernel/elf.cpp` and `src/system/boot/loader/elf.cpp`; Managarm's `kernel/thor/generic/debug.cpp`; Limine's `PROTOCOL.md`.

- **Linux's kallsyms, a table linked in:** a first link with an empty table, a second with the real one, a third when the table moved addresses or linker stubs added names; the passes compared by `nm`, and a final check against `System.map` fails the build with "Inconsistent kallsyms data" [read]. Only text symbols unless `KALLSYMS_ALL` ("300KiB or something like this" more) [read]. Names compressed into up to 256 tokens of common byte pairs, "about 50%"; 32-bit offsets from `_text`; a marker every 256 names; a binary search over the addresses, a symbol's size the gap to the next [read].
- **Linux's format:** `%pS` is `name+0xoff/0xsize`; for a stack trace `%pB` looks up the return address less 1, as a call to a `noreturn` function can be a function's last instruction, so its return address is the next function's first, and prints the offset of the address itself [read].
- **FreeBSD, the loader's table:** the loader hands over the kernel ELF's own symbol and string tables (`MODINFOMD_SSYM`, `MODINFOMD_ESYM`); a module's come from its file's `SHT_SYMTAB`; no second link [read]. The nearest symbol below wins; printed `#0 0x... at name+0x...`, `??` when none [read].
- **Haiku, the same:** its boot loader reads the kernel ELF's `SHT_SYMTAB` and the string table its `sh_link` names; the kernel copies both into its heap (`insert_preloaded_image`); printed `<addr> = name + 0x<off> (image)`, ` (nearest)` past a symbol's size [read]. Its search is linear [unverified].
- **Managarm** prints raw addresses only (`PanicSink::finalize`, "Stacktrace:") [read].
- **On the host:** raw addresses turn into function, file and line from the ELF's DWARF (`llvm-symbolizer`, `llvm-addr2line`, `addr2line`); LLVM's are not installed with our MSYS2 Clang, but MSYS2's GNU `addr2line` and `nm` read our ELF [read].
- **Limine hands over the file:** its Executable File feature gives the whole kernel ELF as loaded (`struct limine_file`: address, size, 4 KiB aligned) [read]. Which memory type holds it is not promised, so the kernel copies what it needs at boot, before it reuses the loader's memory [inf].
- **Ours, measured:** `build/whisker.elf` is 185 KB; its `.symtab` holds 138 entries (3.3 KB), 64 of them functions, and `.strtab` 1.7 KB of names (Nov 26, 2026).

### The plan

**What we copy:** FreeBSD's and Haiku's way, the ELF's own table, not Linux's extra links: no build passes to keep convergent, every function named (static ones too, as `.symtab` keeps them), with its size from `st_size`. It needs the loader to hand over the file; our own UEFI loader (phase 1, later) will, as it loads the file anyway [inf].

- **At boot:** the hand-over asks Limine for the file; the kernel checks the ELF as untrusted input (headers, section table, the symbol and string tables inside the file, each name ended within its table) and copies every function and data symbol (`STT_FUNC`, `STT_OBJECT`, defined, named) into a table sorted by address: address, size, kind, name. A bad file means no names and a warning, never a stop.
- **Room:** static until phase 2's allocator: 2,048 symbols (24 bytes each, 48 KiB) and 32 KiB of names; ours are about 90. Past it, the symbols that fit and a warning [inf]. Sized to the table once there is an allocator.
- **Kept whole, for what comes later** (the user's go, Nov 26, 2026): data symbols and each symbol's kind too, so live patching, tracing and a module's own names can use the same table; a second index by name is added on top when one needs it. A module calls the kernel through its own export list, as Linux's `EXPORT_SYMBOL`, not through this table [inf].
- **A symbol without a size** (`st_size` 0, as some assembly) reaches to the next symbol, as Linux sizes every symbol [read].
- **At a panic:** a binary search for the last symbol starting at or below the return address less 1, as Linux's `%pB`; outside its size, no name. Read only, no lock, nothing allocated.
- **The line:** ` #0 ffffffff80000b93 runPanicTests+0x23/0x60`, the raw address kept for `addr2line`, then Linux's `name+0xoff/0xsize`.
- **Cost:** one pass over the symbols at boot; a search of about 11 steps for 2,000 functions per frame, at a panic only.
- **Tests:** on Windows, the ELF check against made-up files (each broken field), the sort and the search (before the first, at a start, past a size, the last); a boot test whose panic names `runPanicTests` and `kernelMain`.
## Locking, for when there are more cores

- **Linux:** since 5.10 a lock-free ring buffer (writers reserve space by compare-and-swap), so logging works from NMIs and panics; printing to consoles is separate, under the console lock or, newer, atomic ownership a panicking core can take over [read].
- **FreeBSD** stops the other cores first and prints alone; **Managarm** takes an interrupt-safe lock; **Asterinas** a lock so traces do not interleave [read].
- **For us (built, the SMP step's locks):** a spinlock with interrupts off around copying one record into or out of the ring, formatting outside it; the consoles printed by one core at a time, as Linux's console lock, a core finding another printing leaving its line for it, so no core but the printing one waits on the port. Holding one lock across the port's output, as first planned, would make every core logging wait on the slowest console. A panic frees both, as Linux's `zap_locks`. A lock-free ring waits until measurements ask for it [inf].

## The plan

**What it costs:** each line costs its length, once into the ring and once out to the port; the ring is a fixed 64 KiB; a backtrace costs its depth. Nothing runs while nothing is logged.

**What we copy:**
- Linux's eight levels with their names and numbers; lines filtered when printed, not when stored; default threshold 7, as Linux's. `loglevel=`, `quiet` and `debug` come with the settings step.
- Linux's prefix: `[    0.000000] boot: ...`, the time 0 until the clock (phase 3).
- A 64 KiB ring in `.bss` with each record's level, so the framebuffer console replays the boot's lines when it arrives (the next step).
- Our own formatter in `lib/`, tested on Windows: `%d %i %u %x %X %p %s %c %%`, `l ll z h hh`, width, `0`, `-`; no floats, raw `%p`.
- COM1 at 115200, 8N1, FIFOs on, checked by loopback; a missing port turns the serial sink off; each byte waits at most `0xffff` polls; `\r` before `\n`.
- A panic in Linux's order, cut to one core: interrupts off; a guard, so a panic in the panic prints one raw line and halts; `Kernel panic - not syncing: <message>`, the ASCII cat, the call stack, the end marker; halt. Under the boot test, QEMU exits with a panic code.
- Frame-pointer backtraces of at most 32 frames, raw addresses first; names on the host, then in the kernel for the real PC.
