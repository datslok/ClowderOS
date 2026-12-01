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

## Cost

Nothing until run; then one PowerShell start reading the disks. Nothing in the kernel.

## Tests

`tools/test_usb_stick_write.py` (`unittest`), run by `make test`: the checks fed made-up disks (the stick, the Windows disk, the sound card's 0 GB disk), each check's failure on its own and all reported at once; PowerShell's JSON with a partition holding no letter; the settings file missing, filled and the committed example. The query itself is checked by hand on the dev PC, without its BitLocker part, which needs administrator rights.
