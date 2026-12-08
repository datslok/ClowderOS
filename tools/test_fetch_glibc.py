"""Tests of tools/fetch_glibc.py, which builds the boot test's glibc hello world; nothing is downloaded or linked.

Run from the repo root: python -I tools/test_fetch_glibc.py (docs/architecture/external.md)
"""

import contextlib
import hashlib
import io
import sys
import tarfile
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import fetch_glibc  # noqa: E402


# A .deb in memory: an odd-sized member before data.tar.xz, so its padding byte counts.
def deb(files):
    data = io.BytesIO()
    with tarfile.open(fileobj=data, mode="w:xz") as tar:
        for name, content in files.items():
            info = tarfile.TarInfo(name)
            info.size = len(content)
            tar.addfile(info, io.BytesIO(content))
    package = b"!<arch>\n"
    for name, content in (("debian-binary", b"2.0"), ("data.tar.xz", data.getvalue())):
        package += f"{name:<16}{0:<12}{0:<6}{0:<6}{100644:<8}{len(content):<10}`\n".encode()
        package += content + b"\n" * (len(content) % 2)
    return package


DEB = deb({"./lib/libc.a": b"the library", "./lib/other": b"not taken"})
URL = "https://example.com/libc.deb"


def package(sha256=None, files=("libc.a",)):
    return [fetch_glibc.Package(URL, sha256 or hashlib.sha256(DEB).hexdigest(), "./lib/", files)]


class Building(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.program = Path(folder.name) / "hello.elf"
        self.program.write_bytes(b"the old one")
        self.commands = []
        self.inputs = {}

    # Stands in for clang and ld.lld: notes the folder's files, and links by writing the program.
    def run_command(self, command, folder):
        self.commands.append(command[0])
        self.inputs = {file.name: file.read_bytes() for file in Path(folder).iterdir()}
        if command[0] == "ld.lld":
            (Path(folder) / "hello_glibc").write_bytes(b"linked")

    def build(self, packages, get=lambda url: DEB, run_command=None):
        with contextlib.redirect_stdout(io.StringIO()):
            return fetch_glibc.build(packages, self.program, get, run_command or self.run_command)

    def assert_refused(self, problems, text):
        self.assertEqual(len(problems), 1, problems)
        self.assertIn(text, problems[0])
        self.assertEqual(self.program.read_bytes(), b"the old one")

    def test_the_program_is_linked_from_the_packages_files(self):
        self.assertEqual(self.build(package()), [])
        self.assertEqual(self.commands, ["clang", "ld.lld"])
        self.assertEqual(self.inputs, {"libc.a": b"the library", "hello_libc.c": fetch_glibc.SOURCE.read_bytes()})
        self.assertEqual(self.program.read_bytes(), b"linked")

    # Each failure says what went wrong, runs nothing it should not, and keeps the program there was.
    def test_a_wrong_package_is_refused(self):
        self.assert_refused(self.build(package(sha256="0" * 64)), "is not the pinned")
        self.assertEqual(self.commands, [])

    def test_a_missing_file_is_refused(self):
        self.assert_refused(self.build(package(files=("libc.a", "crt1.o"))), "./lib/crt1.o is not in the package")
        self.assertEqual(self.commands, [])

    def test_a_failed_download_is_reported(self):
        def get(url):
            raise OSError("no such host")
        self.assert_refused(self.build(package(), get), "no such host")

    def test_a_failed_link_is_reported(self):
        self.assert_refused(self.build(package(), run_command=lambda command, folder: "ld.lld failed"), "ld.lld failed")


class ThePins(unittest.TestCase):
    # Every object the link names is taken from a package or compiled, so a file dropped from the list is seen here.
    def test_the_link_uses_the_files_taken(self):
        taken = [name for pinned in fetch_glibc.PACKAGES for name in pinned.files]
        linked = [word for word in fetch_glibc.LINK if word.endswith((".o", ".a"))]
        self.assertEqual(sorted(linked), sorted([*taken, "hello_libc.o"]))


if __name__ == "__main__":
    # The report on stdout: PowerShell 5.1 wraps a program's stderr in error records, which clutter the suite's log.
    unittest.main(testRunner=unittest.TextTestRunner(stream=sys.stdout))
