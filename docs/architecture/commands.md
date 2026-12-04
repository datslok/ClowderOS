# Serial commands

Covers: `src/lib/commands.c`, `src/lib/commands.h`, `src/init/commands.c`, `src/init/commands.h`

Commands typed into the running kernel over COM1, so a running kernel can be asked for its state, as GameEngine's `--send` (`docs/research/OS_PLAN.md`). The nearest thing in Linux is magic SysRq on a serial line (a break, then one key), run from the port's interrupt; Linux has no command shell in its kernel. Tests: `tests/commands_test.c`, the receive side's in `tests/serial_test.c`, `boot-commands-test`, and `boot-test`, which rejects the listening line.

## Turning it on

- **Off by default:** the setting `serial_commands` turns it on. On a real machine the serial port is a way in, untrusted input (CLAUDE.md rule 13); neither of the user's machines has one, but a later one might.
- **When:** last in the boot, after every boot test (`commandsStart`, from `kernelMainOnOwnStack`), so no test's line comes between a command and its reply. COM1's ISA line (IRQ 4) is taken, as the boot's IOAPIC check took it before, bytes typed during the boot are dropped, and the received-data interrupt goes on: `command: listening on COM1, IRQ 4 on CPU#1; help lists the commands`.
- **Not listening:** without the setting, a working port (`serial_commands: no working COM1`) or a routed line (`serial_commands: COM1's IRQ 4 not routed (error -28)`).
- **A boot test listening** does not pass at the boot's end: it waits for `quit`, or the runner's time limit fails it.

## A line

`struct CommandLine`, in `src/lib/commands.h`, pure, so the unit tests feed it bytes.

- **Printable ASCII** (`0x20` to `0x7E`) is added; **backspace or DEL** (what most terminals send for the key) takes the last byte back; **CR or LF** ends the line, so a terminal's CR, a pipe's LF and Windows' CR LF each end one: the LF after a CR ends an empty line, which is ignored, as is a line of spaces.
- **Anything else** (an escape: an arrow key's `ESC [ A`, a control byte, UTF-8) spoils the line, as does a byte the chip received bad (`SERIAL_BAD`: a break, a framing or parity error, an overrun); it is refused at its end, `command: refused: a byte that is not plain text`.
- **At most 80 bytes** (`COMMAND_LINE_MAX`, a terminal's width): the rest is dropped and the line refused whole, never cut short and run: `command: refused: longer than 80 bytes`.
- **No echo:** the port does not echo bytes as they come (a byte written from the interrupt would land in the middle of a log line from another core). The line is logged once ended, `command: > memory`, through the log, in order with everything else.

## Running one

- **`commandRun`** looks the line's first word up in a table of `struct Command` (name, arguments, help, run), the kinds-that-grow pattern: a new command is a function and a line in the table. The whole word must match: `mem` is not `memory`. The rest, spaces skipped, goes to `run`; a command whose `arguments` is `nullptr` takes none, and arguments to it are refused.
- **Errors**, Linux's numbers: `-EILSEQ` for a spoiled line, `-ENAMETOOLONG` for an overlong one, `-ENOENT` for an unknown name (`command: unknown; help lists the commands`), `-E2BIG` for arguments to a command taking none.
- **Where it runs:** in COM1's interrupt, on the line's core, as Linux's SysRq runs from the port's receive path: the commands so far are short and safe there. Once phase 4 brings threads, a command needing a task's context (one waiting on other cores with interrupts on) goes to a worker.
- **The interrupt** reads every byte waiting, at most 256 (Linux's `serial8250_rx_chars` bound), so a flood cannot hold a core. Past the bound it turns the received-data interrupt off and on, so the chip raises its line anew: the ISA line is edge-triggered, and a line left high would never interrupt again.

## The commands

| Command | Does |
|---|---|
| `help` | Lists each command, its arguments and what it does |
| `settings [name]` | Every setting's value as `name=value`, or one's (a dash and an underscore the same, as on the command line), written by `settingsFormat` (`docs/architecture/settings.md`); presets and handlers are left out |
| `memory` | Memory's use, the boot's `Memory:` line and `/proc/buddyinfo`'s, now, the buddy's counts read under its lock (`memoryLogStats`) |
| `backtrace` | Every core's call stack by NMI, Linux's `trigger_all_cpu_backtrace` (SysRq `l`) |
| `random` | Reseeds the random numbers now and logs the generation (`docs/architecture/random.md`) |
| `panic` | Panics, `command: panic, as asked over serial`, as SysRq `c` |
| `quit` | Ends QEMU with a pass under `test-exit` (`command: quit: QEMU ends`); refused elsewhere: powering off comes with ACPI |

## From the runner

`tools/qemu_run.py --serial-when <text> <command>` sends a command once the serial log holds the text (`docs/architecture/qemu-runner.md`). `boot-commands-test` chains them, each sent once the reply before it is in the log.

## Cost

Nothing until a byte comes: no poll, no timer. Then one interrupt for up to 8 bytes (the FIFO's trigger), or one when typing pauses for about 4 bytes' time; a command's own cost when a line ends. 104 bytes of state.
