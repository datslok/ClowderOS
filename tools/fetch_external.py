"""Vendors others' code into external/, unmodified, pinned and hash-checked (docs/architecture/external.md).

    python -I tools/fetch_external.py fetch   downloads each pinned archive, checks it, writes its pinned files
    python -I tools/fetch_external.py check   the files in external/ match their pins (run by make test)
Prints each problem and exits 1 if there are any.
"""

import hashlib
import io
import sys
import tarfile
import urllib.request
from dataclasses import dataclass
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]


# A file taken from an archive: where it goes under external/, and its SHA-256.
@dataclass(frozen=True)
class Vendored:
    path: str
    sha256: str


# A download: its address, its SHA-256, and the members taken from it (member name to Vendored).
@dataclass(frozen=True)
class Archive:
    url: str
    sha256: str
    files: dict


# Limine's release; both archives are signed with its key 05D29860D0A0668AAEFB9D691F3C021BECA23821, checked by hand
# when the version changes (docs/architecture/external.md). The source archive carries the matching protocol header.
LIMINE_VERSION = "12.11.1"
LIMINE_RELEASE = f"https://github.com/Limine-Bootloader/Limine/releases/download/v{LIMINE_VERSION}/"
LIMINE_SOURCE = f"limine-{LIMINE_VERSION}/limine-protocol/"

ARCHIVES = [
    Archive(LIMINE_RELEASE + "limine-binary.tar.xz",
            "493312624a0a7a3afadcf8e9993f5418a87258d6b54f9d7ebb914037fe089220", {
                "limine-binary/BOOTX64.EFI": Vendored(
                    "limine/BOOTX64.EFI", "4ddecdc6df2825ae5ce9ade19e48a5145dc753039c2a1ff0c39f9995a3646592"),
                "limine-binary/LICENSE": Vendored(
                    "limine/LICENSE", "f174b8ff78f6f8982a1fc992668f8486eb8cf598f6938923c22e9bb50f8338a8"),
                "limine-binary/3RDPARTY.md": Vendored(
                    "limine/3RDPARTY.md", "98129ecc922ca7520794838aa181c41e17c292af1d37daa45bcc1ddc1ae824a6"),
            }),
    Archive(LIMINE_RELEASE + f"limine-{LIMINE_VERSION}.tar.xz",
            "31518344aa35d0c86910e8a03016a7d742ab7d0e42098c7a7fa322945034d28a", {
                LIMINE_SOURCE + "include/limine.h": Vendored(
                    "limine-protocol/include/limine.h",
                    "bd2fa78d45353725952d7f9bd1fec17e3e19e4721af95f961d4d6b9285a1ffeb"),
                LIMINE_SOURCE + "LICENSE": Vendored(
                    "limine-protocol/LICENSE", "e2b1c35814afb22acbddf7ff567d2b05a467e503628ffea62752bc1f3fa2595c"),
                LIMINE_SOURCE + "PROTOCOL.md": Vendored(
                    "limine-protocol/PROTOCOL.md", "3e702cd9dbfa2ead76eab5b34479fbc507b031d599b56fb5eb1db743cfd08f68"),
            }),
]

# Files no address gives, committed once and only checked: tests/programs/hello_libc.c linked with musl 1.2.6, and
# musl's licence (docs/architecture/external.md says how it was linked). The user's wish: no test needs a download.
COMMITTED = [
    Vendored("musl-hello/hello_musl", "6357a59906ca29a5439f9888e59c6585f278ffc730879fdd26fb1a90543393a0"),
    Vendored("musl-hello/COPYRIGHT", "b870108ec5e7790e9f9919064f1b9421d62d5f9b0e6c230c6adf7ea2da62e97b"),
]


def sha256(data):
    return hashlib.sha256(data).hexdigest()


# The bytes at a URL. A generic client name: nothing about the user leaves the machine.
def download(url):
    request = urllib.request.Request(url, headers={"User-Agent": "fetch-external"})
    with urllib.request.urlopen(request, timeout=60) as response:
        return response.read()


# The pinned members of one downloaded archive, by their path under external/, or the problems found.
def pinned_members(archive, data):
    if sha256(data) != archive.sha256:
        return {}, [f"{archive.url}: SHA-256 {sha256(data)} is not the pinned {archive.sha256}"]
    files = {}
    problems = []
    with tarfile.open(fileobj=io.BytesIO(data), mode="r:*") as tar:
        for member, vendored in archive.files.items():
            try:
                content = tar.extractfile(member).read()
            except (KeyError, AttributeError):
                problems.append(f"{archive.url}: {member} is not in the archive")
                continue
            if sha256(content) != vendored.sha256:
                problems.append(f"{archive.url}: {member} has SHA-256 {sha256(content)}, not the pinned "
                                f"{vendored.sha256}")
            files[vendored.path] = content
    return files, problems


# Downloads every archive and writes its pinned files under external/, only when all of them check out: a bad
# download leaves external/ as it was.
def fetch(archives, external, get=download):
    files = {}
    problems = []
    for archive in archives:
        print(f"fetching {archive.url}")
        found, wrong = pinned_members(archive, get(archive.url))
        files.update(found)
        problems += wrong
    if problems:
        return problems
    for path, content in files.items():
        (external / path).parent.mkdir(parents=True, exist_ok=True)
        (external / path).write_bytes(content)
    return []


# Each pinned file is in external/ with its pinned hash, and external/ holds nothing else.
def check(archives, external, committed=()):
    fetched = {vendored.path: vendored.sha256 for archive in archives for vendored in archive.files.values()}
    pinned = fetched | {vendored.path: vendored.sha256 for vendored in committed}
    problems = []
    for path, expected in pinned.items():
        file = external / path
        cure = "run python -I tools/fetch_external.py fetch" if path in fetched else "restore it from git"
        if not file.is_file():
            problems.append(f"external/{path}: missing; {cure}")
        elif sha256(file.read_bytes()) != expected:
            problems.append(f"external/{path}: not the pinned file (edited?); {cure}")
    present = [file.relative_to(external).as_posix() for file in external.rglob("*") if file.is_file()]
    problems += [f"external/{path}: no pin names it; remove it or pin it in tools/fetch_external.py"
                 for path in sorted(present) if path not in pinned]
    return problems


def main(arguments):
    external = REPO_ROOT / "external"
    if arguments == ["fetch"]:
        problems = fetch(ARCHIVES, external)
    elif arguments == ["check"]:
        problems = check(ARCHIVES, external, COMMITTED)
    else:
        print("usage: fetch_external.py fetch | check")
        return 2
    for line in problems:
        print(line)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
