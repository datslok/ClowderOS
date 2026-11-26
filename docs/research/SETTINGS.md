# Kernel settings and the command line

How the kernel should take its settings from the command line Limine hands over, from how Linux, FreeBSD, Haiku, Managarm and Asterinas do it. Written Nov 26, 2026, before the code; the plan for phase 1's settings step (CLAUDE.md rule 9: every kernel setting in one named place, set from the command line).

Tags: **[read]** is stated in a source, **[inf]** is our inference, **[unverified]** was recalled or summarised, not read in the source itself.

## Sources

- Linux (github.com/torvalds/linux, master): `kernel/params.c`, `init/main.c`, `include/linux/init.h`, `include/linux/moduleparam.h`, `lib/cmdline.c`, `lib/kstrtox.c`, `arch/x86/include/asm/setup.h`, `arch/x86/kernel/setup.c`, `include/uapi/asm-generic/setup.h`, `fs/proc/cmdline.c`, `kernel/printk/printk.c`, `init/Kconfig`; `Documentation/admin-guide/kernel-parameters.rst` and `kernel-parameters.txt`.
- FreeBSD (github.com/freebsd/freebsd-src, main): `sys/sys/kernel.h`, `sys/kern/kern_environment.c`, `sys/sys/sysctl.h`, `sys/sys/reboot.h`.
- Haiku (github.com/haiku/haiku, master): `headers/os/drivers/driver_settings.h`, `headers/private/system/safemode_defs.h`.
- Managarm (github.com/managarm/managarm, master): `kernel/thor/generic/main.cpp`, `kernel/thor/generic/kerncfg.cpp`.
- Asterinas (github.com/asterinas/asterinas, main): `ostd/src/boot/mod.rs`, `kernel/src/lib.rs`.

## Linux: reading the line

- **Words:** split at white space outside double quotes; a quote toggles the state, so `param="a b"` is one word, and a quote may sit mid-word [read, `lib/cmdline.c` `next_arg`].
- **Name and value:** the first `=` splits them. Quotes are stripped only at the value's edges; there is no escape: "You can use " around spaces, but can't escape "" [read].
- **No value and empty value differ:** `foo` gives no value, `foo=` an empty one. A setting that needs a value refuses none (`-EINVAL`), except booleans, where a bare name means true [read, `kernel/params.c` `parse_one`, `param_set_bool`].
- **Names:** dashes and underscores are the same (`parameqn`, `dash2underscore`), otherwise exact and case-sensitive: "ALL kernel parameters listed below are CASE SENSITIVE" [read].
- **`--`:** the kernel's words end at a bare `--`; everything after goes to init as arguments [read, `parse_args`; `kernel-parameters.rst`].
- **Repeats:** each set overwrites, so the last wins [read]. Some handlers gather instead: `console=` keeps up to `MAX_CMDLINECONSOLES` (8) consoles [read, `printk.c`], the last one preferred [unverified].
- **Length:** `COMMAND_LINE_SIZE` is 2048 on x86 (512 in the generic header); `setup_arch` copies with `strscpy`, so a longer line is cut at 2047 bytes, silently [read, `arch/x86/kernel/setup.c`].

## Linux: declaring and applying

- **Declared beside the code,** gathered by the linker: `early_param("loglevel", fn)` and `__setup("name=", fn)` put a `struct obs_kernel_param` in `.init.setup`; `module_param(name, type, perm)` and `core_param` put a `struct kernel_param` (name, ops, the variable) in `__param` [read, `init.h`, `moduleparam.h`].
- **Typed values:** `kernel_param_ops` has `set` and `get`; the standard types (`bool`, `int`, `uint`, `charp`, ...) are ready-made [read].
- **Names of parts:** a built-in module's settings take its name as a prefix, `printk.time=`, `usbcore.blinkenlights=` [read].
- **Phases:** `start_kernel` prints the line, runs every early setting (`parse_early_param`), then one pass (`parse_args`) over the module and core settings and the `__setup` ones; settings tied to an initcall level are applied at that level [read, `init/main.c`].
- **Bad values** are logged and the boot goes on, the default kept: "`%s' invalid for parameter `%s'", "`%s' too large for parameter `%s'"; an early one, "Malformed early option '%s'" [read, `params.c`, `init/main.c`].
- **Unknown words** go to user space: with `=` into init's environment, without into its arguments; a name with a `.` is left for modules and not passed on; `BOOT_IMAGE=` is dropped. Logged once: `Unknown kernel command line parameters "%s", will be passed to user space.` [read]. At most 32 of each (`CONFIG_INIT_ENV_ARG_LIMIT`); past it the kernel panics, "Too many boot %s vars at `%s'" [read].

## Linux: values

- **Booleans** (`kstrtobool`): the first character decides, `y Y t T 1 e E` true, `n N f F 0 d D` false, and `on`/`off`; the rest is ignored, so `yes` and `disable` work [read, `lib/kstrtox.c`].
- **Integers** (`kstrto*`, base 0): `0x` is hex, a leading `0` octal (`08` is an error), a sign allowed; `-EINVAL` for syntax, `-ERANGE` for overflow [read].
- **Sizes** (`memparse`): a number, then one of `K M G T P E` (any case), each 1024 times the last; no `B` [read, `lib/cmdline.c`].
- **Strings** (`charp`): at most 1024 characters, else "string parameter too long" [read].

## Linux: what user space sees

- **`/proc/cmdline`:** the line as given, `BOOT_IMAGE=` and all, plus a newline; parsing works on a copy [read, `fs/proc/cmdline.c`, `setup_command_line`].
- **`/sys/module/<name>/parameters/`:** each setting with a read permission, writable when its permission allows [read].
- **The log's settings:** `loglevel=` (`[KNL,EARLY]`, 0-7, lines below it print), `quiet` (console level 4), `debug` (console level 10), `ignore_loglevel` (print everything) [read, `kernel-parameters.txt`, `init/main.c`]; `printk.time=` is `module_param_named(time, ...)` in `printk.c` [read].

## FreeBSD

- **The kernel environment:** the loader hands over `name=value` strings (`loader.conf`, the boot prompt), at most 512 (`KENV_SIZE`) [read, `kern_environment.c`].
- **Tunables:** `TUNABLE_INT("name", &variable)` adds a `SYSINIT` at `SI_SUB_TUNABLES` that reads the variable from the environment [read, `kernel.h`]. A bad value keeps the compiled default, silently, except booleans: `Environment variable %s has non-boolean value "%s"` [read].
- **One declaration, two uses:** a `sysctl` with `CTLFLAG_RDTUN` or `CTLFLAG_RWTUN` is both the boot setting and the runtime knob: "Default value is loaded from getenv()" [read, `sysctl.h`].
- **Sizes:** `k m g t` suffixes, base 0 numbers [read, `getenv_quad`].
- **Unknown names:** nothing warns in `kern_environment.c` [read]; elsewhere [unverified].

## Haiku, Managarm, Asterinas

- **Haiku:** settings are files of `name value` lines, read through `driver_settings` (`get_driver_boolean_parameter`); boot-menu choices are safe-mode settings with fixed names (`disable_smp`, `disable_acpi`, `fail_safe_video_mode`, ...) [read, headers].
- **Managarm:** the command line comes as an ELF note filled by its loader, parsed by `frg::parse_arguments` over a table of `frg::option{"thor.contig-reserve", frg::as_number(...)}`: one table, typed options, names prefixed by the part [read, `main.cpp`]. User space asks a kernel service (`kerncfg`, `GetCmdlineRequest`) for the line [read].
- **Asterinas:** the line is kept in `BootInfo.kernel_cmdline`; an early parser (a weak symbol the kernel overrides) gives the log level and the early console before anything else [read, `ostd/src/boot/mod.rs`]. Its full syntax [unverified].

## What we have now

- `lib/command_line.c`'s `commandLineHas` looks for whole words; `kernelMain` checks four test switches by hand (`test-exit`, `test-panic`, `test-panic-in-panic`, `test-screen`).
- `boot/limine_copy.c` keeps up to 2047 bytes and refuses a longer line (`-E2BIG`), which stops the boot; Linux cuts it.
- The log's console level and the console's font are fixed in code.

## The plan

**What it costs:** one pass over at most 2 KiB at boot, each word compared with each setting's name (tens of settings); nothing after boot. Memory: the settings' own variables, and the line kept once for `/proc/cmdline`.

**What we copy:**
- **Linux's line, to the letter:** its words, quotes, `=`, dashes as underscores, case, `--`, the last repeat winning; its value rules (`kstrtobool`, base-0 integers, `memparse` sizes, 1024-character strings); its messages for bad values and unknown words; unknown words kept for init by its rule (with `=` its environment, without its arguments, with a `.` dropped, at most 32 of each), passed on once there is an init (phase 5).
- **Declared beside the code, gathered in one table each:** each system declares its settings in one table of its own (`const struct Setting logSettings[]`: name, type, the variable, limits), as Managarm's option table and Linux's `module_param`; `kernelMain` names each table once. Adding a setting is one line in its system's table; a system is one registration line [inf]. No linker section, so the Windows tests read the same tables.
- **Types:** boolean, integer with a range, size, a choice among names, a bounded string; a value outside its range is invalid, as Linux's `-ERANGE`.
- **When:** right after the hand-over is read, before the screen console starts, so `quiet` or `loglevel=` already applies to the screen's replay of the boot. The serial console starts before (it reports a bad hand-over); its level is applied when the settings are.
- **The first settings:** Linux's `loglevel=`, `quiet`, `debug`, `ignore_loglevel`; the console's font, our own `console.font=` (`8x16`, `16x32`), as Linux's `fbcon=font:` names Linux's fonts; the boot tests' four switches, as booleans.
- **A line too long** is cut at 2047 bytes, as Linux, with a warning Linux does not print, so it is not silent [inf].
- **Later:** `/proc/cmdline` (the line as given) with the file system (phase 5); each setting also a runtime knob in `/sys/module/<name>/parameters/`, from the same table, as FreeBSD's `CTLFLAG_RWTUN`.

**Tests:** on Windows, the tokenizer against Linux's cases (quotes, `=`, `--`, dashes, repeats), each type's accepted and refused values with Linux's numbers, the messages, the unknown words' routing and limits; a boot test with `loglevel=` and a bad value, read from the serial log.
