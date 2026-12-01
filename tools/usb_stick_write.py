"""Writes ClowderOS's boot folder to the user's USB stick, named by its serial; only the user runs it, as administrator.

CLAUDE.md rule 3: Claude writes to no disk (the commands hook blocks this script for Claude). The disk is found by the
serial in usb-stick.local.json (git-ignored; usb-stick.example.json shows the form) and checked before anything else.

Run from the repo root, in an administrator PowerShell: python -I tools/usb_stick_write.py (docs/architecture/usb-stick.md)
"""

import ctypes
import json
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path

TOOLS = Path(__file__).resolve().parent
SETTINGS = TOOLS / "usb-stick.local.json"
EXAMPLE = TOOLS / "usb-stick.example.json"

# The example's serial: a fresh clone names no disk, so it writes nothing.
PLACEHOLDER = "the stick's serial number, as Get-Disk shows it"

# Room for the 1 GiB partition and GPT's tables, at the small end; at the big end, sticks are sold in decimal GB and
# anything past 256 GB is more likely a drive holding someone's data.
SMALLEST = 2 * 2**30
LARGEST = 256 * 10**9

# Every disk, as JSON: its facts, its partitions' paths, and whether a volume on it has BitLocker on or is locked.
# Get-BitLockerVolume needs administrator rights, as the writing does. A partition with no letter has null among its
# paths; the output is UTF-8, as PowerShell 5.1 would otherwise print the console's code page.
DISKS_QUERY = r"""
[Console]::OutputEncoding = [Text.Encoding]::UTF8
$bitLocker = @(Get-BitLockerVolume -ErrorAction Stop | Where-Object {
    $_.ProtectionStatus -ne 'Off' -or $_.VolumeStatus -ne 'FullyDecrypted' } | ForEach-Object { $_.MountPoint.TrimEnd('\') })
ConvertTo-Json -Depth 4 -InputObject @(Get-Disk | ForEach-Object {
    $parts = @(Get-Partition -DiskNumber $_.Number -ErrorAction SilentlyContinue)
    $paths = @($parts | ForEach-Object { $_.AccessPaths } | Where-Object { $_ } | ForEach-Object { $_.TrimEnd('\') })
    [pscustomobject]@{
        number = $_.Number; model = $_.FriendlyName; serial = "$($_.SerialNumber)"; bus = "$($_.BusType)"
        size = $_.Size; boot = $_.IsBoot; system = $_.IsSystem
        encrypted = @($paths | Where-Object { $bitLocker -contains $_ }).Count -gt 0
        partitions = @($parts | ForEach-Object {
            [pscustomobject]@{ number = $_.PartitionNumber; paths = @($_.AccessPaths); size = $_.Size } })
    }
})
"""


# One disk as Windows reports it. partitions: (number, drive letter like "F:" or "", size in bytes).
@dataclass
class Disk:
    number: int
    model: str
    serial: str
    bus: str
    size: int
    boot: bool
    system: bool
    partitions: list
    encrypted: bool


# A partition's drive letter from its access paths ("F:\" and "\\?\Volume{...}\"), or "" when it has none.
def drive_letter(paths):
    letters = [path.rstrip("\\") for path in paths if path and len(path.rstrip("\\")) == 2 and path[1] == ":"]
    return letters[0] if letters else ""


# The disks from DISKS_QUERY's JSON.
def disks_from_json(text):
    if not text.strip():
        return []
    return [Disk(number=item["number"], model=(item["model"] or "").strip(), serial=(item["serial"] or "").strip(),
                 bus=item["bus"], size=item["size"], boot=item["boot"], system=item["system"],
                 partitions=[(part["number"], drive_letter(part["paths"]), part["size"]) for part in item["partitions"]],
                 encrypted=item["encrypted"])
            for item in json.loads(text)]


# The stick's serial from the local settings file; the placeholder when the file does not exist yet.
def serial_from(file):
    if not file.is_file():
        return PLACEHOLDER
    return json.loads(file.read_text(encoding="utf-8"))["serial"].strip()


# Why the disk with this serial must not be written, every reason found; empty when it is the user's stick.
def stick_problems(disks, serial):
    serial = serial.strip()
    if serial in ("", PLACEHOLDER):
        return [f"No stick named: put its serial in {SETTINGS.name}, in the form of {EXAMPLE.name}."]
    matching = [disk for disk in disks if disk.serial.strip() == serial]
    if len(matching) != 1:
        return [f"{len(matching)} disks have the serial {serial}, not one: is the stick plugged in?"]
    disk = matching[0]
    problems = []
    if disk.bus != "USB":
        problems.append(f"Disk {disk.number} is on {disk.bus or 'an unknown bus'}, not USB.")
    if disk.boot or disk.system:
        problems.append(f"Disk {disk.number} is a disk Windows boots or runs from.")
    if not SMALLEST <= disk.size <= LARGEST:
        problems.append(f"Disk {disk.number} holds {disk.size:,} bytes, outside 2 GiB to 256 GB.")
    if disk.encrypted:
        problems.append(f"Disk {disk.number} has a BitLocker volume: someone's data.")
    return problems


# The disk, for the user to recognise: number, model, size, serial and partitions.
def describe(disk):
    lines = [f"Disk {disk.number}: {disk.model}, {disk.size / 10**9:.1f} GB, {disk.bus}, serial {disk.serial}"]
    lines += [f"  partition {number}: {letter or 'no letter'}, {size / 10**9:.1f} GB"
              for number, letter, size in disk.partitions]
    return "\n".join(lines)


# Runs a PowerShell script and returns what it printed; a failure stops with PowerShell's own message.
def powershell(script):
    result = subprocess.run(["powershell", "-NoProfile", "-NonInteractive", "-Command", script], capture_output=True,
                            text=True, encoding="utf-8")
    if result.returncode != 0:
        sys.exit(f"PowerShell failed:\n{result.stderr.strip()}")
    return result.stdout


def main():
    if not ctypes.windll.shell32.IsUserAnAdmin():
        sys.exit("Run this from an administrator PowerShell: reading BitLocker's state and writing a disk need it.")
    disks = disks_from_json(powershell(DISKS_QUERY))
    problems = stick_problems(disks, serial_from(SETTINGS))
    if problems:
        usb = [disk for disk in disks if disk.bus == "USB"]
        sys.exit("\n".join(["Not written:"] + problems + ["", "USB disks now:"] + [describe(disk) for disk in usb]))
    stick = next(disk for disk in disks if disk.serial.strip() == serial_from(SETTINGS))
    print(f"The stick, checked:\n{describe(stick)}\nNothing written yet: the writing is the next stage.")


if __name__ == "__main__":
    main()
