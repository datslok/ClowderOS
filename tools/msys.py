"""Finds MSYS2's programs, which are not on the permanent PATH (CLAUDE.md, Build and test)."""

import shutil
from pathlib import Path

# Where MSYS2's UCRT64 programs are installed.
MSYS_BIN = Path("C:/msys64/ucrt64/bin")


# A program by name: on PATH, else MSYS2's; None when neither has it.
def program(name):
    found = shutil.which(name)
    if found is not None:
        return found
    installed = MSYS_BIN / f"{name}.exe"
    return str(installed) if installed.is_file() else None
