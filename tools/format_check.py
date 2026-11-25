"""Checks that every C file of ours matches .clang-format (docs/architecture/format-check.md).

Run from the repo root: python -I tools/format_check.py. Prints each unformatted file and exits 1 if there are any.
The hook formats each file Claude writes; this catches files edited by hand.
"""

import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

# C files we format, outside the folders that hold what we did not write (Limine, uACPI) or what is built.
FORMATTED_FILE = re.compile(r"\.(c|h)$")
UNFORMATTED_FOLDERS = ("build/", "external/")

# Folders never walked: git's own, besides the unformatted ones.
SKIPPED_FOLDERS = {".git", "build", "external"}

# Where MSYS2 puts clang-format when it is not on PATH (CLAUDE.md, Build and test).
MSYS_CLANG_FORMAT = Path("C:/msys64/ucrt64/bin/clang-format.exe")

# Files per clang-format run: one run for all files is fastest, but a Windows command line holds 32767 characters.
FILES_PER_RUN = 200

# A clang-format complaint begins with the file it is about: "src/a.c:1:4: error: code should be clang-formatted".
COMPLAINT = re.compile(r"^(.+?):\d+:\d+: (error|warning):", re.MULTILINE)


# Whether a file is ours to format: a .c or .h inside the project, outside build/ and external/.
def wants_format(path, root):
    try:
        relative = Path(path).resolve().relative_to(Path(root).resolve()).as_posix()
    except ValueError:
        return False
    return bool(FORMATTED_FILE.search(relative)) and not relative.startswith(UNFORMATTED_FOLDERS)


# The clang-format program: on PATH, else MSYS2's; None when neither exists.
def clang_format():
    found = shutil.which("clang-format")
    if found is not None:
        return found
    return str(MSYS_CLANG_FORMAT) if MSYS_CLANG_FORMAT.is_file() else None


# Every file of ours to format, as sorted repo paths; skipped folders are never entered, so build/ costs nothing.
def formatted_files(root):
    paths = []
    for folder, subfolders, names in os.walk(root):
        subfolders[:] = [name for name in subfolders if name not in SKIPPED_FOLDERS]
        for name in names:
            file = Path(folder) / name
            if wants_format(file, root):
                paths.append(file.relative_to(root).as_posix())
    return sorted(paths)


# The files clang-format would change, one problem each, in path order.
def unformatted(root):
    program = clang_format()
    if program is None:
        return ["format: clang-format was not found: install it with MSYS2 (pacman)"]
    paths = formatted_files(root)
    named = set()
    failures = []
    for first in range(0, len(paths), FILES_PER_RUN):
        batch = paths[first:first + FILES_PER_RUN]
        result = subprocess.run([program, "--dry-run", "--Werror", f"--style=file:{root / '.clang-format'}", *batch],
                                cwd=root, capture_output=True, text=True)
        complaints = {match.group(1).replace("\\", "/") for match in COMPLAINT.finditer(result.stderr)}
        # A failure naming no file is clang-format's own (a bad .clang-format): never a pass.
        if result.returncode != 0 and not complaints:
            failures.append(f"format: clang-format failed: {result.stderr.strip()}")
        named.update(complaints)
    return failures + [f"format: {path}: does not match .clang-format" for path in sorted(named)]


def main(root):
    problems = unformatted(root)
    for problem in problems:
        print(problem)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main(Path(__file__).resolve().parents[1]))
