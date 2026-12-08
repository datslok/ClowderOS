"""Builds the boot test's glibc hello world on this PC, from Debian's glibc (docs/architecture/external.md).

    python -I tools/fetch_glibc.py   downloads two pinned packages (5 MB), checks them, links tests/programs/hello_libc.c
Only that one test needs it: without it the boot test skips it. The program is git-ignored, as sharing it would mean
sharing glibc's source too (LGPL). Prints each problem and exits 1 if there are any.
"""

import io
import subprocess
import sys
import tarfile
import tempfile
from dataclasses import dataclass
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import fetch_external  # noqa: E402
import msys  # noqa: E402

REPO_ROOT = Path(__file__).resolve().parents[1]
SOURCE = REPO_ROOT / "tests/programs/hello_libc.c"
PROGRAM = REPO_ROOT / "tests/programs/hello_glibc.local.elf"


# A Debian package: its address, its SHA-256, and the files taken from one of its folders.
@dataclass(frozen=True)
class Package:
    url: str
    sha256: str
    folder: str
    files: tuple


# Debian's archive of every version it ever shipped, as it was on one day.
SNAPSHOT = "https://snapshot.debian.org/archive/debian/20261207T000000Z/pool/main/"

PACKAGES = [
    Package(SNAPSHOT + "g/glibc/libc6-dev_2.44-3_amd64.deb",
            "93fed5274dc89e10a9c77dc008e53052ac80517cbe543a03d8760114dbe7509f",
            "./usr/lib/x86_64-linux-gnu/", ("crt1.o", "crti.o", "crtn.o", "libc.a")),
    Package(SNAPSHOT + "g/gcc-15/libgcc-15-dev_15.3.0-8_amd64.deb",
            "d5acaf06f17a469287916cc9570d427fe0e2df31da1d2b31980ee71ca47fbf4a",
            "./usr/lib/gcc/x86_64-linux-gnu/15/", ("crtbeginT.o", "crtend.o", "libgcc.a", "libgcc_eh.a")),
]

COMPILE = ["clang", "-target", "x86_64-unknown-linux-gnu", "-O2", "-c", "hello_libc.c", "-o", "hello_libc.o"]
LINK = ["ld.lld", "-static", "-s", "-m", "elf_x86_64", "-z", "noexecstack", "-o", "hello_glibc", "crt1.o", "crti.o",
        "crtbeginT.o", "hello_libc.o", "--start-group", "libgcc.a", "libgcc_eh.a", "libc.a", "--end-group", "crtend.o",
        "crtn.o"]


# The bytes of data.tar.xz in a .deb: an ar archive, each member a 60-byte header (its name first, its size at 48) and
# its bytes, padded to an even length. None when there is none.
def package_data(deb):
    place = len(b"!<arch>\n")
    while place + 60 <= len(deb):
        name = deb[place:place + 16].decode("ascii", "replace").strip().rstrip("/")
        size = int(deb[place + 48:place + 58])
        place += 60
        if name == "data.tar.xz":
            return deb[place:place + size]
        place += size + size % 2
    return None


# A downloaded package's wanted files by name, and the problems found.
def package_files(package, deb):
    if fetch_external.sha256(deb) != package.sha256:
        return {}, [f"{package.url}: SHA-256 {fetch_external.sha256(deb)} is not the pinned {package.sha256}"]
    files = {}
    problems = []
    with tarfile.open(fileobj=io.BytesIO(package_data(deb)), mode="r:xz") as tar:
        for name in package.files:
            try:
                files[name] = tar.extractfile(package.folder + name).read()
            except (KeyError, AttributeError):
                problems.append(f"{package.url}: {package.folder}{name} is not in the package")
    return files, problems


# A command run in folder: the problem, or None.
def run(command, folder):
    program = msys.program(command[0])
    if program is None:
        return f"{command[0]} not found: install it with MSYS2 (docs/architecture/build.md)"
    result = subprocess.run([program, *command[1:]], cwd=folder, capture_output=True, text=True, errors="replace")
    return None if result.returncode == 0 else f"{command[0]} failed:\n{result.stderr}"


# Downloads, checks and links; program is written only once all of it worked.
def build(packages, program, get=fetch_external.download, run_command=run):
    files = {"hello_libc.c": SOURCE.read_bytes()}
    problems = []
    for package in packages:
        print(f"fetching {package.url}")
        try:
            deb = get(package.url)
        except OSError as error:
            problems.append(f"{package.url}: {error}")
            continue
        found, wrong = package_files(package, deb)
        files.update(found)
        problems += wrong
    if problems:
        return problems
    with tempfile.TemporaryDirectory() as folder:
        for name, content in files.items():
            (Path(folder) / name).write_bytes(content)
        for command in (COMPILE, LINK):
            problem = run_command(command, folder)
            if problem is not None:
                return [problem]
        program.write_bytes((Path(folder) / "hello_glibc").read_bytes())
    return []


def main():
    problems = build(PACKAGES, PROGRAM)
    for line in problems:
        print(line)
    if not problems:
        print(f"built {PROGRAM.relative_to(REPO_ROOT).as_posix()}: make test now runs it")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
