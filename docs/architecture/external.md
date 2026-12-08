# Others' code in `external/`

Covers: `tools/fetch_external.py`, `tools/test_fetch_external.py`, `tools/fetch_glibc.py`, `tools/test_fetch_glibc.py`, `src/boot/limine.conf`, `.gitattributes`

Code from outside lives in `external/`, unmodified: fetched by a script, pinned to one version, and checked byte for byte (CLAUDE.md rule 11). The files are committed, so a clone builds offline and every version bump shows in git's history.

| Command | Does |
|---|---|
| `python -I tools/fetch_external.py fetch` | Downloads each pinned archive, checks its SHA-256 and each file's, then writes the files; any mismatch writes nothing |
| `python -I tools/fetch_external.py check` | Each pinned file is in `external/` with its hash, and nothing else is there |
| `python -I tools/test_fetch_external.py` | Its tests, also run by `make test`; one of them is `check` on the repo, so a hand edit fails the suite |

## What is vendored

| Folder | From | Licence |
|---|---|---|
| `external/limine/` | `BOOTX64.EFI` (Limine for x86-64 UEFI), `LICENSE`, `external/limine/3RDPARTY.md`, from the release's `limine-binary.tar.xz` | BSD-2-Clause; the third-party file holds the notices of code Limine bundles, which must ship with it |
| `external/limine-protocol/` | `external/limine-protocol/include/limine.h` (the hand-over the kernel reads), `external/limine-protocol/PROTOCOL.md` (its specification), `LICENSE`, from the release's source archive | 0BSD |
| `external/musl-hello/` | `hello_musl`: `tests/programs/hello_libc.c` linked with musl 1.2.6; `COPYRIGHT`, musl's | MIT |

Version: Limine 12.11.1, from github.com/Limine-Bootloader/Limine. The header comes from the same release's source archive, not the protocol repo, so it matches the loader; the protocol repo has no version tags.

**UEFI only:** the dev PC and QEMU's OVMF both boot UEFI, so Limine's BIOS files and its `limine bios-install` tool are left out, and no image tool (`xorriso`) is needed.

## Pins and signatures

`ARCHIVES` in `tools/fetch_external.py` holds each archive's URL and SHA-256, and each file's path and SHA-256: one place for every pin. `.gitattributes` keeps LF in every text file on every OS (`* text=auto eol=lf`), marks pictures and disk images binary, and marks `external/**` as not text, so git never changes a line ending under the pins.

Limine signs its release archives with GPG key `05D29860D0A0668AAEFB9D691F3C021BECA23821`. The signature is checked by hand when the version changes, with `gpgv` (it needs no agent): export the key from a keyserver into a file, then `gpgv --keyring <key file> <archive>.sig <archive>`. The pinned hashes then guard every later fetch.

**Bumping a version:** change `LIMINE_VERSION`, check the new archives' signatures, put their hashes and the files' in `ARCHIVES`, run `fetch`, delete files no pin names (`check` lists them), and boot.

## The libc hello worlds

`tests/programs/hello_libc.c` linked with others' libcs, for the boot test (`exec.md`). musl's is committed finished; glibc's is built by a script on each PC that wants it (why: `docs/research/LIBC_START.md`). `COMMITTED` in `tools/fetch_external.py` pins musl's: `check` covers it, `fetch` never touches it, git restores it.

| Program | Libraries | Kept |
|---|---|---|
| `hello_musl`, 22 KB | Alpine's `musl-dev` 1.2.6-r7 (SHA-256 `4919412b97031273abfb67a863b51a93b3cdbd7e76e8740d73a9409660c4843d`) | `external/musl-hello/` |
| `hello_glibc`, 695 KB | Debian's `libc6-dev` 2.44-3 (`93fed5274dc89e10a9c77dc008e53052ac80517cbe543a03d8760114dbe7509f`), `libgcc-15-dev` 15.3.0-8 (`d5acaf06f17a469287916cc9570d427fe0e2df31da1d2b31980ee71ca47fbf4a`) | Only on a PC, git-ignored, in `tests/programs/` as `hello_glibc.local.elf`; without it the boot test passes and `make test` ends with the command that builds it |

**`python -I tools/fetch_glibc.py`**, once, builds glibc's: both packages from Debian's archive of every version (snapshot.debian.org), refused unless their SHA-256 is the pinned one, then compiled and linked by the Clang and lld that build the kernel. A failure keeps the program there was. The next `make test` runs it; after deleting the program, `make clean`. Its tests, run by `make test`, download nothing.

Both compiled with `clang -target x86_64-unknown-linux-gnu -O2 -c`, then linked from the unpacked packages' files:

- **musl:** `ld.lld -static -s -m elf_x86_64 -z noexecstack -o hello_musl crt1.o crti.o hello_libc.o libc.a crtn.o`
- **glibc:** the same options, then `crt1.o crti.o crtbeginT.o hello_libc.o --start-group libgcc.a libgcc_eh.a libc.a --end-group crtend.o crtn.o`

## The boot folder

`make boot` (part of `make`) builds `build/boot/`, what a UEFI disk holds; each boot test builds `build/<name>/`, the same with its `cmdline:` added to the entry, such as `test-exit test-panic` (`docs/architecture/boot-tests.md`):

| File | From |
|---|---|
| `build/boot/EFI/BOOT/BOOTX64.EFI` | `external/limine/BOOTX64.EFI`: the path UEFI firmware starts on a removable disk |
| `limine.conf` | `src/boot/limine.conf`: no menu wait, Limine's messages on the serial port, one entry booting `boot():/whisker.elf` with the Limine protocol, slid at random (`kaslr: yes`, `docs/research/KASLR.md`) |
| `whisker.elf` | The kernel |

**In QEMU** the folder is the disk itself, read-only, with no image built: `-drive if=none,id=boot,format=raw,file=fat:build/boot,readonly=on -device virtio-blk-pci,drive=boot`. It must be a virtio disk: q35's default IDE disk refuses a read-only backing ("Block node is read-only"). Limine's messages, its panics included, reach the serial log.

## Privacy check

Licences carry their authors' published notices, emails included, so the privacy check looks in `external/` only for the private list's words (`docs/architecture/personal-check.md`).

## Cost

Nothing at run time and nothing per build beyond copying three files; network only on `fetch`, when a version changes, and once for glibc's hello world.
