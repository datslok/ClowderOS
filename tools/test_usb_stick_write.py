"""Tests of tools/usb_stick_write.py: the checks that the disk about to be written is the user's USB stick.

Run from the repo root: python -I tools/test_usb_stick_write.py (docs/architecture/usb-stick.md)
"""

import json
import sys
import tempfile
import unittest
from dataclasses import replace
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import usb_stick_write  # noqa: E402

GIB = 2**30

# A 32 GB stick as Windows reports it, its serial the one in the settings.
STICK = usb_stick_write.Disk(number=3, model="Test Stick", serial="STICK-0001", bus="USB", size=30752636928,
                             boot=False, system=False, partitions=[(1, "F:", 30751588352)], encrypted=False)

# The disk Windows runs from, and a sound card's 0 GB "disk" on USB, as on the dev PC.
WINDOWS = usb_stick_write.Disk(number=0, model="Test NVMe", serial="NVME-0001", bus="NVMe", size=2000398934016,
                               boot=True, system=True, partitions=[(3, "C:", 1999226535936)], encrypted=False)
SOUND_CARD = usb_stick_write.Disk(number=2, model="Test Recovery", serial="SOUND-0001", bus="USB", size=0,
                                  boot=False, system=False, partitions=[], encrypted=False)


def problems(stick, serial="STICK-0001"):
    return usb_stick_write.stick_problems([WINDOWS, SOUND_CARD, stick], serial)


class TheStick(unittest.TestCase):
    # The right stick passes, whatever else is plugged in.
    def test_right_stick_passes(self):
        self.assertEqual(problems(STICK), [])

    # Windows pads some serials with spaces; they are trimmed on both sides, nothing else is loosened.
    def test_padding_is_trimmed(self):
        self.assertEqual(problems(replace(STICK, serial=" STICK-0001  "), serial="STICK-0001 "), [])
        self.assertNotEqual(problems(STICK, serial="stick-0001"), [])

    # The serial must name exactly one disk: none plugged in, or two alike, and nothing is written.
    def test_serial_names_one_disk(self):
        self.assertNotEqual(problems(STICK, serial="STICK-0002"), [])
        self.assertNotEqual(usb_stick_write.stick_problems([STICK, replace(STICK, number=4)], "STICK-0001"), [])

    # The example's placeholder, or no serial, means the local file was not filled in: the answer says which file.
    def test_serial_must_be_set(self):
        for found in [problems(STICK, serial=usb_stick_write.PLACEHOLDER), problems(replace(STICK, serial=""), "")]:
            self.assertEqual(len(found), 1)
            self.assertIn(usb_stick_write.SETTINGS.name, found[0])

    # Only a USB disk: an NVMe or SATA drive holds Windows or the projects.
    def test_only_usb(self):
        for bus in ["NVMe", "SATA", "RAID", "SAS", ""]:
            self.assertNotEqual(problems(replace(STICK, bus=bus)), [], bus)

    # Never the disk Windows boots or runs from, even one on USB.
    def test_never_windows_disks(self):
        self.assertNotEqual(problems(replace(STICK, boot=True)), [])
        self.assertNotEqual(problems(replace(STICK, system=True)), [])

    # 2 GiB to 256 GB: room for the 1 GiB partition, and nothing big enough to be a drive holding data.
    def test_size(self):
        for size in [0, 2 * GIB - 1, 256 * 10**9 + 1]:
            self.assertNotEqual(problems(replace(STICK, size=size)), [], size)
        for size in [2 * GIB, 256 * 10**9]:
            self.assertEqual(problems(replace(STICK, size=size)), [], size)

    # The sound card's 0 GB disk is refused even if its serial were set.
    def test_sound_card_refused(self):
        self.assertNotEqual(problems(STICK, serial="SOUND-0001"), [])

    # A BitLocker volume on it is someone's data.
    def test_bitlocker_refused(self):
        self.assertNotEqual(problems(replace(STICK, encrypted=True)), [])

    # Every failed check is reported, not only the first.
    def test_all_problems_reported(self):
        self.assertEqual(len(problems(replace(STICK, bus="NVMe", boot=True, encrypted=True))), 3)


class ReadingDisks(unittest.TestCase):
    # PowerShell's JSON as the query prints it: a partition with no letter has null among its paths.
    def test_json(self):
        text = json.dumps([{"number": 3, "model": "Test Stick", "serial": "STICK-0001 ", "bus": "USB",
                            "size": 30752636928, "boot": False, "system": False, "encrypted": False,
                            "partitions": [{"number": 1, "paths": ["F:\\", "\\\\?\\Volume{x}\\"], "size": 5},
                                           {"number": 2, "paths": [None], "size": 6}]}])
        disk = usb_stick_write.disks_from_json(text)[0]
        self.assertEqual((disk.number, disk.serial, disk.partitions), (3, "STICK-0001", [(1, "F:", 5), (2, "", 6)]))

    # No disks at all is an empty list, not a crash.
    def test_empty(self):
        self.assertEqual(usb_stick_write.disks_from_json("[]"), [])
        self.assertEqual(usb_stick_write.disks_from_json(""), [])


class Settings(unittest.TestCase):
    # The serial from the local file; a missing file is the placeholder, so the check says to fill it in.
    def test_serial_from_file(self):
        with tempfile.TemporaryDirectory() as folder:
            file = Path(folder) / "usb-stick.local.json"
            self.assertEqual(usb_stick_write.serial_from(file), usb_stick_write.PLACEHOLDER)
            file.write_text('{"serial": "STICK-0001"}', encoding="utf-8")
            self.assertEqual(usb_stick_write.serial_from(file), "STICK-0001")

    # The committed example holds the placeholder, so a fresh clone writes nothing.
    def test_example_is_placeholder(self):
        self.assertEqual(usb_stick_write.serial_from(usb_stick_write.EXAMPLE), usb_stick_write.PLACEHOLDER)


if __name__ == "__main__":
    unittest.main()
