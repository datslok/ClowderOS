"""Lists the kernel's calls and jumps to the retpoline thunk, for the boot to rewrite (docs/architecture/retpolines.md).

Run from the repo root: python -I tools/retpoline_places.py <kernel linked with --emit-relocs> <assembly file>.
The make rule links the kernel once without the list, runs this on it, and links it again with the list. The places are
the linker's own record (its relocations). The code is also disassembled, to refuse a plain call or jump by pointer,
which a program could steer, and to check that both readings name the same places.
"""

import re
import subprocess
import sys
from pathlib import Path

# python -I leaves the script's folder off the path.
sys.path.insert(0, str(Path(__file__).resolve().parent))
import msys  # noqa: E402

THUNK = "__x86_indirect_thunk_r11"
CODE_START = "kernelCodeStart"

# The relocation sits in the branch's distance, past the CS prefix and the opcode.
DISTANCE_AT = 2

# Plain calls by pointer, each run before any program: the function they are in (Linux's ANNOTATE_RETPOLINE_SAFE).
PLAIN_ALLOWED = {
    "kernelMain": "the boot's move to its own stack (cpuSwitchStack)",
    "trampolineLong": "another core's first call into the kernel",
}

RELOCATION = re.compile(r"^([0-9a-f]+)\s+[0-9a-f]+\s+(\S+)\s+[0-9a-f]+\s+(\S+)(?:\s+([-+])\s+([0-9a-f]+))?\s*$", re.M)
FUNCTION = re.compile(r"^[0-9a-f]+ <(.+)>:$")
INSTRUCTION = re.compile(r"^\s*([0-9a-f]+):\s+(.*)$")
PLAIN = re.compile(r"\b(?:call|jmp)[a-z]*\s+\*")
TO_THUNK = re.compile(rf"\b(?:call|j)[a-z]*\s+0x[0-9a-f]+ <{THUNK}>\s*$")


class PlacesError(Exception):
    pass


# The places by the linker's record, from llvm-readelf -r: a branch is PLT32; PC32 is the patching taking the thunk's
# address.
def recorded_places(relocations):
    places = set()
    for offset, kind, symbol, sign, addend in RELOCATION.findall(relocations):
        if symbol == THUNK and kind == "R_X86_64_PLT32" and (sign, addend) == ("-", "4"):
            places.add(int(offset, 16) - DISTANCE_AT)
    return places


# The same places by the instructions, from llvm-objdump -d; and the plain branches by pointer, each "function: text".
def read_code(code):
    places, plain = set(), []
    function = ""
    for line in code.splitlines():
        if match := FUNCTION.match(line):
            function = match[1]
        elif match := INSTRUCTION.match(line):
            if TO_THUNK.search(line):
                places.add(int(match[1], 16))
            elif PLAIN.search(match[2]):
                plain.append((function, " ".join(line.split())))
    return places, plain


def find_places(relocations, code):
    recorded = recorded_places(relocations)
    read, plain = read_code(code)
    refused = [f"{function}: {text}" for function, text in plain if function not in PLAIN_ALLOWED]
    if refused:
        raise PlacesError("plain calls or jumps by pointer, which a program could steer (in assembly use CALL_R11, "
                          "arch/asm.h; many in C: objects older than the flags, make clean):\n" + "\n".join(refused))
    if recorded != read:
        raise PlacesError("the linker's record and the instructions differ at "
                          + ", ".join(hex(place) for place in sorted(recorded ^ read)[:8]))
    if not recorded:
        raise PlacesError("no calls or jumps to the thunk: built without the retpoline flags?")
    return sorted(recorded)


def assembly(places, code_start):
    rows = "".join(f"    .long {CODE_START} + {place - code_start:#x} - .\n" for place in places)
    return ("// Made by tools/retpoline_places.py: the calls and jumps to the retpoline thunk (arch/retpoline.h).\n"
            '    .section .retpoline_places, "a", @progbits\n' + rows)


def run(name, *arguments):
    program = msys.program(name)
    if program is None:
        raise PlacesError(f"{name} not found (docs/architecture/build.md)")
    result = subprocess.run([program, *arguments], capture_output=True, text=True, encoding="utf-8")
    if result.returncode != 0:
        raise PlacesError(f"{name}: {result.stderr.strip()}")
    return result.stdout


def code_start(symbols):
    match = re.search(rf"^([0-9a-f]+) \S {CODE_START}$", symbols, re.M)
    if match is None:
        raise PlacesError(f"no {CODE_START} in the kernel's symbols")
    return int(match[1], 16)


def main(arguments):
    if len(arguments) != 2:
        sys.exit(__doc__)
    kernel, output = arguments
    try:
        places = find_places(run("llvm-readelf", "-r", "-W", kernel),
                             run("llvm-objdump", "-d", "--no-show-raw-insn", kernel))
        text = assembly(places, code_start(run("llvm-nm", kernel)))
    except PlacesError as error:
        sys.exit(f"{kernel}: {error}")
    Path(output).parent.mkdir(parents=True, exist_ok=True)
    Path(output).write_text(text, encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main(sys.argv[1:])
