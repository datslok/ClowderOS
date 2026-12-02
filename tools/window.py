"""Writes a line to the window's own screen, past any redirection, as tests.exe draws its bar (tests/progress.c).

    python -I tools/window.py <text>
The visible runner (tools/visible_tests.ps1) sends make's output to a log file, so the window shows only what is
written to its screen: Windows' CONOUT$. Without a window (a hidden shell) nothing is written; elsewhere than Windows
neither, as there CONOUT$ would be a new file.
"""

import os
import sys


def write(line, opener=open, system=os.name):
    if system != "nt":
        return
    try:
        with opener("CONOUT$", "w", encoding="utf-8") as screen:
            screen.write(line + "\n")
    except OSError:
        pass


if __name__ == "__main__":
    write(" ".join(sys.argv[1:]))
