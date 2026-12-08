"""Tests of tools/fetch_external.py, which vendors others' code into external/, pinned and hash-checked.

Run from the repo root: python -I tools/test_fetch_external.py (docs/architecture/external.md)
"""

import contextlib
import hashlib
import io
import sys
import tarfile
import tempfile
import unittest
from pathlib import Path

TOOLS_FOLDER = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS_FOLDER))

import fetch_external  # noqa: E402

REPO_ROOT = TOOLS_FOLDER.parent


def sha256(data):
    return hashlib.sha256(data).hexdigest()


# A .tar.xz archive in memory holding these members (name to bytes).
def archive(members):
    buffer = io.BytesIO()
    with tarfile.open(fileobj=buffer, mode="w:xz") as tar:
        for name, data in members.items():
            info = tarfile.TarInfo(name)
            info.size = len(data)
            tar.addfile(info, io.BytesIO(data))
    return buffer.getvalue()


BOOT = b"MZ boot program"
LICENSE = b"BSD licence\r\n"
ARCHIVE = archive({"pkg/BOOT.EFI": BOOT, "pkg/LICENSE": LICENSE, "pkg/other.bin": b"not vendored"})
URL = "https://example.com/pkg.tar.xz"


def pins(archive_hash=None, boot_hash=None):
    return [fetch_external.Archive(URL, archive_hash or sha256(ARCHIVE), {
        "pkg/BOOT.EFI": fetch_external.Vendored("pkg/BOOT.EFI", boot_hash or sha256(BOOT)),
        "pkg/LICENSE": fetch_external.Vendored("pkg/LICENSE", sha256(LICENSE)),
    })]


class Fetching(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.external = Path(folder.name) / "external"
        self.downloaded = []

    def download(self, url):
        self.downloaded.append(url)
        return ARCHIVE

    def fetch(self, archives):
        output = io.StringIO()
        with contextlib.redirect_stdout(output):
            problems = fetch_external.fetch(archives, self.external, self.download)
        return problems

    # Only the pinned members are written, byte for byte (a CRLF stays a CRLF), at their pinned paths.
    def test_pinned_members_are_written_unmodified(self):
        self.assertEqual(self.fetch(pins()), [])
        self.assertEqual(self.downloaded, [URL])
        self.assertEqual((self.external / "pkg/BOOT.EFI").read_bytes(), BOOT)
        self.assertEqual((self.external / "pkg/LICENSE").read_bytes(), LICENSE)
        self.assertFalse((self.external / "pkg/other.bin").exists())

    # An archive that is not the pinned one is refused, and nothing is written.
    def test_a_wrong_archive_writes_nothing(self):
        problems = self.fetch(pins(archive_hash="0" * 64))
        self.assertEqual(len(problems), 1, problems)
        self.assertIn(URL, problems[0])
        self.assertFalse(self.external.exists())

    # A member whose hash differs from its pin is refused, and nothing is written, not even the good ones.
    def test_a_wrong_member_writes_nothing(self):
        problems = self.fetch(pins(boot_hash="0" * 64))
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("pkg/BOOT.EFI", problems[0])
        self.assertFalse(self.external.exists())

    # A pinned member missing from the archive is refused.
    def test_a_missing_member_is_refused(self):
        archives = pins()
        archives[0].files["pkg/gone.h"] = fetch_external.Vendored("pkg/gone.h", sha256(b""))
        problems = self.fetch(archives)
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("pkg/gone.h", problems[0])


class Checking(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.external = Path(folder.name) / "external"
        (self.external / "pkg").mkdir(parents=True)
        (self.external / "pkg/BOOT.EFI").write_bytes(BOOT)
        (self.external / "pkg/LICENSE").write_bytes(LICENSE)

    def test_matching_files_pass(self):
        self.assertEqual(fetch_external.check(pins(), self.external), [])

    # A vendored file edited by hand, or with its line endings changed, fails.
    def test_an_edited_file_fails(self):
        (self.external / "pkg/LICENSE").write_bytes(LICENSE.replace(b"\r\n", b"\n"))
        problems = fetch_external.check(pins(), self.external)
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("pkg/LICENSE", problems[0])

    def test_a_missing_file_fails(self):
        (self.external / "pkg/BOOT.EFI").unlink()
        problems = fetch_external.check(pins(), self.external)
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("pkg/BOOT.EFI", problems[0])

    # A file no pin names (left from an older version, or added by hand) fails, so external/ holds only pinned files.
    def test_an_unpinned_file_fails(self):
        (self.external / "pkg/extra.txt").write_bytes(b"x")
        problems = fetch_external.check(pins(), self.external)
        self.assertEqual(len(problems), 1, problems)
        self.assertIn("pkg/extra.txt", problems[0])

    # A committed file no archive holds is pinned too; edited or missing, git has it, not fetch.
    def test_a_committed_file_is_checked(self):
        committed = [fetch_external.Vendored("own/program", sha256(b"ELF"))]
        (self.external / "own").mkdir()
        (self.external / "own/program").write_bytes(b"ELF")
        self.assertEqual(fetch_external.check(pins(), self.external, committed), [])
        (self.external / "own/program").write_bytes(b"ELF2")
        edited = fetch_external.check(pins(), self.external, committed)
        (self.external / "own/program").unlink()
        missing = fetch_external.check(pins(), self.external, committed)
        for problems in (edited, missing):
            self.assertEqual(len(problems), 1, problems)
            self.assertIn("own/program", problems[0])
            self.assertIn("restore it from git", problems[0])


class TheRepo(unittest.TestCase):
    # The committed files match the real pins: what make test checks.
    def test_external_matches_its_pins(self):
        self.assertEqual(fetch_external.check(fetch_external.ARCHIVES, REPO_ROOT / "external", fetch_external.COMMITTED), [])

    # Each pinned path is unique, so no two archives write the same file.
    def test_pinned_paths_are_unique(self):
        paths = [vendored.path for archive in fetch_external.ARCHIVES for vendored in archive.files.values()]
        self.assertEqual(len(paths), len(set(paths)))


if __name__ == "__main__":
    # The report on stdout: PowerShell 5.1 wraps a program's stderr in error records, which clutter the suite's log.
    unittest.main(testRunner=unittest.TextTestRunner(stream=sys.stdout))
