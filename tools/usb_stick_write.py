"""Writes ClowderOS's boot folder to the user's USB stick, named by its serial; only the user runs it, as administrator.

CLAUDE.md rule 3: Claude writes to no disk (the commands hook blocks this script for Claude). The disk is found by the
serial in usb-stick.local.json (git-ignored; usb-stick.example.json shows the form) and checked before anything else.

Run from the repo root, in an administrator PowerShell: python -I tools/usb_stick_write.py (docs/architecture/usb-stick.md)
"""

import ctypes
import hashlib
import json
import shutil
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path

TOOLS = Path(__file__).resolve().parent
BOOT_FOLDER = TOOLS.parent / "build" / "boot"

# What the boot folder must hold (docs/architecture/external.md): the firmware's file on a USB stick, Limine's
# settings and the kernel.
BOOT_FILES = ["EFI/BOOT/BOOTX64.EFI", "limine.conf", "whisker.elf"]

# One partition is enough for the boot folder (a few MiB) and small enough that Windows formats it FAT32 on any build.
PARTITION_SIZE = 2**30
LABEL = "CLOWDEROS"

# The EFI system partition's GPT type. Set last: Windows gives no drive letter to one, and the files go in by letter.
ESP_TYPE = "{c12a7328-f81f-11d2-ba4b-00a0c93ec93b}"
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


# Whether the user's answer is the word yes: a bare y or Enter could be a slip.
def confirmed(answer):
    return answer.strip().lower() == "yes"


# The boot folder's files that make has not built.
def missing_boot_files(folder):
    return [name for name in BOOT_FILES if not (folder / name).is_file()]


# A string as PowerShell's single-quoted literal, where only a doubled quote stands for a quote: nothing in it runs.
def quoted(text):
    return "'" + text.replace("'", "''") + "'"


# The PowerShell erasing the stick and making its partition; prints the new partition's drive letter. It checks the
# disk again first, in the same script, as Windows may have renumbered the disks since the check. Clear-Disk can leave
# an MBR disk initialized as MBR (the dev PC's stick did), so each style is made GPT its own way; a stopped run repeats.
def write_script(number, serial):
    return f"""
$ErrorActionPreference = 'Stop'
$disk = Get-Disk -Number {number}
if ("$($disk.SerialNumber)".Trim() -ne {quoted(serial)} -or "$($disk.BusType)" -ne 'USB' -or $disk.IsBoot -or
        $disk.IsSystem) {{
    throw 'Disk {number} is no longer the stick: nothing written.'
}}
if ($disk.NumberOfPartitions -gt 0) {{ Clear-Disk -Number {number} -RemoveData -RemoveOEM -Confirm:$false }}
$style = "$((Get-Disk -Number {number}).PartitionStyle)"
if ($style -eq 'RAW') {{ Initialize-Disk -Number {number} -PartitionStyle GPT }}
if ($style -eq 'MBR') {{ Set-Disk -Number {number} -PartitionStyle GPT }}
$part = New-Partition -DiskNumber {number} -Size {PARTITION_SIZE} -AssignDriveLetter
Format-Volume -Partition $part -FileSystem FAT32 -NewFileSystemLabel {LABEL} -Confirm:$false | Out-Null
(Get-Partition -DiskNumber {number} -PartitionNumber $part.PartitionNumber).DriveLetter
"""


# The files of the source folder whose copy differs or is missing, by path with forward slashes.
def differing_files(source, copy):
    def digest(file):
        return hashlib.sha256(file.read_bytes()).digest() if file.is_file() else None

    files = sorted(file.relative_to(source).as_posix() for file in source.rglob("*") if file.is_file())
    return [file for file in files if digest(source / file) != digest(copy / file)]


# Runs a PowerShell script and returns what it printed; a failure stops with PowerShell's own message.
def powershell(script):
    result = subprocess.run(["powershell", "-NoProfile", "-NonInteractive", "-Command", script], capture_output=True,
                            text=True, encoding="utf-8")
    if result.returncode != 0:
        sys.exit(f"PowerShell failed:\n{result.stderr.strip()}")
    return result.stdout


# The checked stick, or a stop with every reason and the USB disks plugged in.
def find_stick():
    disks = disks_from_json(powershell(DISKS_QUERY))
    serial = serial_from(SETTINGS)
    problems = stick_problems(disks, serial)
    if problems:
        usb = [disk for disk in disks if disk.bus == "USB"]
        sys.exit("\n".join(["Not written:"] + problems + ["", "USB disks now:"] + [describe(disk) for disk in usb]))
    return next(disk for disk in disks if disk.serial.strip() == serial)


# Copies the boot folder onto the new partition, flushes Windows' cache and reads every file back.
def copy_boot_folder(letter):
    root = Path(f"{letter}:/")
    shutil.copytree(BOOT_FOLDER, root, dirs_exist_ok=True)
    powershell(f"Write-VolumeCache -DriveLetter {letter}")
    differing = differing_files(BOOT_FOLDER, root)
    if differing:
        sys.exit(f"Read back different from build/boot: {', '.join(differing)}. Run the script again.")


def main():
    if not ctypes.windll.shell32.IsUserAnAdmin():
        sys.exit("Run this from an administrator PowerShell: reading BitLocker's state and writing a disk need it.")
    missing = missing_boot_files(BOOT_FOLDER)
    if missing:
        sys.exit(f"build/boot lacks {', '.join(missing)}: run make first.")
    stick = find_stick()
    print(f"{describe(stick)}\n\nEverything on this disk will be erased.")
    if not confirmed(input("Type yes to write ClowderOS to it: ")):
        sys.exit("Nothing written.")
    letter = powershell(write_script(stick.number, stick.serial)).strip()
    if len(letter) != 1 or not letter.isalpha():
        sys.exit(f"The partition got no drive letter ({letter!r}): Windows' automount may be off. Nothing copied.")
    copy_boot_folder(letter)
    part = f"-DiskNumber {stick.number} -PartitionNumber 1"
    esp = subprocess.run(["powershell", "-NoProfile", "-NonInteractive", "-Command",
                          f"$ErrorActionPreference = 'Stop'; Set-Partition {part} -GptType '{ESP_TYPE}'"],
                         capture_output=True, text=True)
    if esp.returncode != 0:
        print(f"Note: the partition stays a basic data one (Windows refused the EFI type: {esp.stderr.strip()}).")
    print(f"Written and read back: {', '.join(BOOT_FILES)}. Eject the stick in Windows before unplugging it.")


if __name__ == "__main__":
    main()
