# Settings and the command line

Covers: `src/settings/`, `src/lib/command_line.c`, `src/lib/command_line.h`, `src/lib/value.c`, `src/lib/value.h`

How the kernel reads the command line Limine hands over: as Linux reads its own, word by word and value by value, so a line written for Linux means the same here. Why it is built so, with sources: `docs/research/SETTINGS.md`. Each setting is declared once, in its system's table (CLAUDE.md rule 9).

## The words

`commandLineNext(&line, &word)` in `src/lib/command_line.h` reads one word and moves past it; it points into the line and writes nothing, so the line stays as given for `/proc/cmdline`.

- **Split at white space** (C's `isspace`: space, tab, newline, vertical tab, form feed, carriage return), any run of it.
- **Name and value:** the first `=` after the word's first character splits them. `a=` has an empty value, `a` none (`value` is `nullptr`); `a=b=c` is `a` with `b=c`.
- **Quotes** protect white space: `param="spaces in here"` is one word, its value without the quotes. A quote is taken off a value's ends and a word's that starts with one, and stays anywhere else (`a"b c"d`). There is no escape; a quote never closed runs to the line's end.
- **`--`** bare ends the kernel's words: `commandLineNext` returns false and leaves `line` at what follows, init's arguments. `--=1` is an ordinary word.
- **Names:** `commandLineNameIs` compares exactly, case and all, but a dash and an underscore count as the same: `ignore-loglevel` is `ignore_loglevel`.

## The values

`src/lib/value.h`, on text of a given length (a value inside the line ends in no `'\0'`). Each returns 0, `-EINVAL` for text that is not the value, or `-ERANGE` past 64 bits, and leaves the result alone on an error, so a setting keeps its default:

| Function | As Linux's | Takes |
|---|---|---|
| `valueParseBool` | `kstrtobool` | The first character: `y t 1 e` true, `n f 0 d` false, any case; or `on`, `off`. The rest is not read, so `yes` and `disable` work |
| `valueParseSigned`, `valueParseUnsigned` | `kstrtoll`, `kstrtoull`, base 0 | `0x` for hex, a leading `0` for octal (`08` is refused), else decimal; one sign (`-` only when signed); one trailing newline |
| `valueParseSize` | `memparse` | An unsigned number, then perhaps `K M G T P E` (any case), each 1024 times the one before: `64M` |

- **Sizes are stricter than `memparse`,** which leaves what follows to its caller, saturates a shift past 64 bits and wraps long digits: a size here is the whole value (`1MB` is refused), and one past 64 bits is `-ERANGE`.
- **Comma lists:** `valueEachWord` hands a handler's value to a function word by word, empty words too, as Linux's `strsep(&str, ",")` loops; the first refusal ends it. `hpet=`, `mitigations=`, `retbleed=` and `test-elf-skip=` use it.
- **`0x` without a hex digit** is octal 0 and an `x` to Linux, refused either way, so the digit is not looked at.

## The settings

`src/settings/settings.h`, in layer 2, below every system that declares settings (`docs/LAYOUT.md`). Each system keeps one table, `kernelMain` names each table once:

```c
static const struct Setting LOG_SETTINGS[] = {
    {.name = "loglevel", .type = SETTING_INTEGER, .variable = &level, .minimum = INT_MIN, .maximum = INT_MAX},
    {.name = "quiet", .type = SETTING_PRESET, .variable = &level, .preset = LOG_CONSOLE_LEVEL_QUIET},
};
const struct SettingsTable logSettings = SETTINGS_TABLE(LOG_SETTINGS);
settingsApply(line, tables, tableCount, &report, &unknown);
```

| Type | The variable | Its value |
|---|---|---|
| `SETTING_BOOL` | `bool` | Linux's booleans; a bare name is true, as `param_set_bool` |
| `SETTING_INTEGER` | `int` | A number from `minimum` to `maximum` |
| `SETTING_SIZE` | `uint64_t` | A size (`64M`) up to `maximum` |
| `SETTING_CHOICE` | `int` | The index of the value among `choices`, exactly as written |
| `SETTING_STRING` | `char[size]` | The value copied, at most `size - 1` characters |
| `SETTING_PRESET` | `int` | Set to `preset` whatever the value, as Linux's `quiet` and `debug` |
| `SETTING_HANDLER` | the handler's | `handler` called with each word's value (`nullptr` for none), as Linux's `__setup` functions: words of one name add up (`mce=`); its error refuses the word |

- **One pass, the last wins:** each word sets its setting as it comes, so a repeated name ends with its last value; a handler sees every word and decides. A setting with no value but a boolean or a preset is refused, as Linux's `parse_one`.
- **A refused value** keeps the default, the boot going on, reported as Linux's `parse_args` words it: ``Booting kernel: `abc' invalid for parameter `loglevel'``, or ``too large`` for a string past its room. A value outside its range is invalid, as `kstrtoint`'s `-ERANGE` is.
- **Problems go out through the caller's `SettingsReport`** (an error and a notice, each a format and its arguments), as `settings/` sits below the log.
- **Unknown words are init's,** as Linux's `unknown_bootoption`: without `=` its arguments, with one its environment, a repeated environment name keeping its first place with the new value (by its exact name). Not init's: a name with a dot (a module's, left for its loader, as NVIDIA's `nvidia.NVreg_...`), and the boot loaders' `BOOT_IMAGE=...` and anything starting `kexec`. They are listed in one notice, the arguments first: `Unknown kernel command line parameters "single x=1", will be passed to user space.` Kept in `SettingsUnknown` for init (phase 5), with what follows `--` (`afterDashes`, `nullptr` without one).
- **Init's limits:** 32 arguments (`SETTINGS_INIT_ARGUMENTS_MAX`, Linux's `MAX_INIT_ARGS` besides init's name) and 31 environment strings (`MAX_INIT_ENVS` less `HOME=/` and `TERM=linux`). Past either, Linux panics, `Too many boot init vars at `<word>'`: `settingsApply` returns `-E2BIG` with the word and the kind (`init` or `env`), drops later unknown words and lists none; the settings still apply.
- **One named place:** `settingsCheckTables` refuses a name declared twice, in one table or two, dashes counting as underscores.
- **Read back:** `settingsFormat` writes a setting's value as text, cut to fit: a boolean `Y` or `N` as Linux's `param_get_bool`, a number in decimal, a size in bytes, a choice by its name, a string as it is; `-EOPNOTSUPP` for a preset or a handler, which hold no value of their own. For the serial command `settings` (`docs/architecture/commands.md`).
- **Cost:** each word compared with each setting's name, once at boot; nothing after.

## The kernel's settings

`kernelMain` applies them right after the hand-over is read and logged, before the screen console starts, so the font and the log's level apply to it; the serial console started before and printed the lines so far. Refused values are errors and the unknown words a notice, at Linux's levels (`pr_err`, `pr_notice`) and without the `boot: ` prefix. Past init's limits the kernel panics as Linux does, once the screen console shows it. `settingsCheckTables` runs first: a name declared twice is a panic.

| Table | Setting | Does |
|---|---|---|
| `logSettings` (`src/log/log.c`) | `loglevel=` | The console level, any number (`docs/architecture/log.md`) |
| | `quiet`, `debug` | The console level 4, 10 |
| | `ignore_loglevel` | Every line prints, whatever the level |
| `fontSettings` (`src/log/font.c`) | `console.font=` | `auto`, `8x16` or `16x32` (`docs/architecture/console.md`) |
| `buddySettings` (`src/mm/buddy.c`) | `init_on_alloc` | Every block zeroed as the buddy hands it out; on by default, `init_on_alloc=0` off (`docs/architecture/memory.md`) |
| | `pcp_batch=`, `pcp_high=` | The per-core caches' batch (0 to 1024 pages) and high mark (0 to 65536); 0, the default, for Linux's sizes from each pool and the cores (`docs/architecture/memory.md`); Linux's names inside, not on its command line |
| `addressSpaceSettings` (`src/mm/address_space.c`) | `stack_guard_gap=` | Linux's, in pages, 256 (1 MiB) by default: how far a growing stack stays above the region below it (`docs/architecture/address-spaces.md`) |
| | `sysctl.vm.mmap_min_addr=` | Linux's sysctl by the command line's `sysctl.` form (Linux 5.8 on), a size, 64 KiB by default: the lowest address a stack grows to or a gap search returns |
| | `sysctl.vm.max_map_count=` | Linux's sysctl, the same way, 65530 by default: the most regions a space holds |
| | `ignore_rlimit_data` | Linux's: a program past `RLIMIT_DATA` is only warned about, not refused |
| `ptiSettings` (`src/mm/pti.c`) | `pti=`, `nopti` | Linux's: `auto` (the default, on CPUs with Meltdown), `on`, `off`; `nopti` is `off` (`docs/architecture/pti.md`) |
| `tlbSettings` (`src/mm/tlb.c`) | `nopcid`, `noinvpcid` | Linux's: the CPU's PCID or INVPCID left unused (`docs/architecture/pcid.md`) |
| `acpiSettings` (`src/acpi/acpi.c`) | `acpi=` | Linux's `force` (the default: there is no list of machines to keep from), `off` (no tables read), `rsdt` (the RSDT, not the XSDT) (`docs/architecture/acpi.md`) |
| `apicSettings` (`src/irq/apic.c`) | `nox2apic` | The xAPIC's page, not x2APIC's MSRs, unless firmware locked x2APIC on (`docs/architecture/apic.md`) |
| `clockSettings` (`src/time/kernel_clock.c`) | `tsc=` | `auto` (the default: the TSC must say it is invariant to be the clock), or Linux's `reliable` (trusted without it, as QEMU's software CPU needs) or `unstable` (never the clock) (`docs/architecture/time.md`) |
| | `clocksource=` | Linux's `tsc`, `hpet` or `acpi_pm`: that counter is the clock when it can be; `auto`, the default, the best (`docs/architecture/time.md`) |
| `layoutSettings` (`src/mm/layout.c`) | `nokaslr` | Linux's: the direct map, vmalloc and page array at their fixed places; the kernel's own slide is Limine's `kaslr` line, and the kernel warns when it slid anyway (`docs/architecture/memory.md`) |
| `hpetSettings` (`src/time/kernel_hpet.c`) | `hpet=`, `nohpet` | Linux's `disable` (the HPET not used) and `force` (its bogus base mended, used despite PC10), comma-separated; `nohpet` is `hpet=disable` (`docs/architecture/time.md`) |
| `mceSettings` (`src/mce/mce.c`) | `mce=`, `nomce`, `mce.check_interval=` | Linux's machine-check words, each `mce=` adding one; the poll's interval in seconds (`docs/architecture/mce.md`) |
| `schedSettings` (`src/sched/kernel_sched.c`) | `sched_base_slice_ns=` | EEVDF's base slice on every core as given, 100 us to 100 ms, as Linux's debugfs `base_slice_ns` (Linux has no boot word); else scaled by the cores (`docs/architecture/sched.md`) |
| `TEST_SETTINGS` (`src/init/main.c`) | `test-exit`, `test-panic`, `test-panic-in-panic`, `test-double-free`, `test-double-kfree`, `test-screen`, `test-idle`, ... | The boot tests' switches (`docs/architecture/boot-tests.md`) |
| | `test-elf-skip=` | Programs `test-elf` leaves out, comma-separated, the words adding up; for a real machine, which lacks the boot test's fixed date (`clock_check`) |

## Tests

- `tests/command_line_test.c`: white space, `=` (first, empty, none, a leading one), quotes (around a value, a word, inside a word, never closed, a lone one), `--` (bare, with a value, at the end), names (dashes, case, prefixes).
- `tests/settings_test.c`: each type's value, a bare boolean, the last value winning, a preset ignoring its value, a handler seeing each word, dashes, strings with quotes and at their room; each refused value and its message, ranges, a string too large; unknown words to init's arguments and environment, a repeated environment name, modules' and boot loaders' words dropped, `--`, init's two limits; names declared twice.
- `tests/kernel_settings_test.c`: the log's levels by `loglevel=`, `quiet` and `debug`, any number, a refused one; `ignore_loglevel` printing a debug line at level 0; `console.font=` against the screen's rule and back to `auto`; `init_on_alloc` on, off and on; `pcp_batch` and `pcp_high` 0 by default, set, a batch past a block refused, 0 again; `stack_guard_gap=` in pages, `sysctl.vm.mmap_min_addr=` and `sysctl.vm.max_map_count=` by their dotted names, their defaults and back; `hpet=`'s words, comma-separated, and those refused; the kernel's tables naming each setting once.
- `tests/value_test.c`: every boolean Linux takes and some it refuses, the length respected; each base, signs, the newline, malformed numbers, the exact 64-bit edges; each size suffix, malformed sizes, sizes past 64 bits; a word matched whole; comma lists split with their empty words, a refusal ending one, no value refused.
