# The USB stick

Covers: `tools/usb_stick_write.py`, `tools/test_usb_stick_write.py`, `tools/usb-stick.example.json`

Real machines boot ClowderOS from a USB stick, never from their own disks. The stick is written by one script, which only the user runs, in an administrator PowerShell: `python -I tools/usb_stick_write.py`. Claude writes to no disk (CLAUDE.md rule 3); the commands hook blocks the script for Claude (`docs/architecture/hooks.md`).

## Naming the stick

The stick is named by its serial number, in `tools/usb-stick.local.json`: git-ignored, as a serial is a detail of the user's own device. The committed `tools/usb-stick.example.json` shows the form and holds a placeholder, so a fresh clone names no disk and writes nothing. `Get-Disk` shows the serial; the script also lists the USB disks plugged in when it refuses.

## The checks

The script reads every disk in one PowerShell call (`DISKS_QUERY`, as JSON), then refuses unless all hold, reporting every reason found:

- **One disk:** exactly one disk has the serial, compared exactly once spaces are trimmed (Windows pads some serials); none or two, nothing is written.
- **On USB:** an NVMe or SATA drive holds Windows or the projects.
- **Not Windows' disks:** never the disk Windows boots from or runs from (`IsBoot`, `IsSystem`), even on USB.
- **2 GiB to 256 GB:** room for the 1 GiB partition and GPT's tables; anything bigger is more likely a drive holding data. A sound card's 0 GB "disk" on USB fails here.
- **No BitLocker:** a volume on it with protection on, or not fully decrypted, is someone's data. `Get-BitLockerVolume` needs administrator rights, which the writing needs anyway.

It then shows the disk: number, model, size, bus, serial and partitions.

## Writing

- **Built first:** the script refuses if `build/boot/` lacks a file of `BOOT_FILES` (the firmware's file, Limine's settings, the kernel); building is make's job.
- **The word yes:** everything on the disk is erased only after the user types `yes`; a bare `y` or Enter stops.
- **Checked again, in the same script:** Windows may renumber disks between the check and the write (a device plugged in), so the PowerShell that erases re-reads the disk by number and throws unless its serial, bus and boot flags still match. The serial goes in as a single-quoted literal with quotes doubled, so nothing in it runs.
- **The partition:** the disk is cleared if it holds partitions, then made GPT by its style: a raw disk initialized, an MBR one converted (`Clear-Disk` leaves an MBR disk initialized as MBR), a GPT one kept; so a run stopped halfway can be repeated. It gets one 1 GiB partition, formatted FAT32 and labelled `CLOWDEROS`. 1 GiB holds the boot folder (a few MiB) and stays under the 32 GB that older Windows builds format as FAT32.
- **Copied and read back:** the boot folder is copied by its drive letter, Windows' cache flushed (`Write-VolumeCache`), and every file read back and compared by SHA-256; a difference stops with the files named.
- **The EFI type last:** the partition then gets the EFI system partition's GPT type. Windows gives no letter to such a partition, so it is set after the copy; if Windows refuses, the script says so and the partition stays basic data. On the first stick Windows accepted it and kept the letter. The firmware looks for `\EFI\BOOT\BOOTX64.EFI` on a FAT file system of the stick; whether the UEFI specification requires the EFI type there is not yet checked (its site refused the download).

## Cost

Nothing until run; then one PowerShell start reading the disks. Nothing in the kernel.

## Tests

`tools/test_usb_stick_write.py` (`unittest`), run by `make test`: the checks fed made-up disks (the stick, the Windows disk, the sound card's 0 GB disk), each check's failure on its own and all reported at once; PowerShell's JSON with a partition holding no letter; the settings file missing, filled and the committed example; the answer `yes` and the near misses; the write script's re-check before `Clear-Disk` and its quoting of a hostile serial; a boot folder missing files; copies compared, a changed byte and a missing file named. The PowerShell is checked by hand: the query run on the dev PC without its BitLocker part, which needs administrator rights, and both scripts read by PowerShell's parser without running. The erasing itself runs only when the user runs the script.
