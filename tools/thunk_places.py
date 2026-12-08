"""Lists the kernel's branches to the thunks, for the boot to rewrite (docs/architecture/retpolines.md).

Run from the repo root: python -I tools/thunk_places.py <kernel linked with --emit-relocs> <assembly file>.
The make rule links the kernel once without the lists, runs this on it, and links it again with them. One list is of the
calls and jumps by pointer, one of the returns. The places are the linker's own record (its relocations). The code is
also disassembled, to refuse a plain call or jump by pointer or a plain return, which a program could steer, and to
check that both readings name the same places. With the lists go the jumps that calls by pointer take on a CPU with ITS.
"""

import re
import subprocess
import sys
from pathlib import Path

# python -I leaves the script's folder off the path.
sys.path.insert(0, str(Path(__file__).resolve().parent))
import msys  # noqa: E402

POINTER_THUNK = "__x86_indirect_thunk_r11"
RETURN_THUNK = "__x86_return_thunk"
SECTIONS = {POINTER_THUNK: ".retpoline_places", RETURN_THUNK: ".return_places"}
CODE_START = "kernelCodeStart"

# The relocation sits in the branch's distance, past the CS prefix and the opcode.
DISTANCE_AT = 2

# Where a place's plain call and plain jump end, and the jumps in a cache line's second half (arch/retpoline.c).
PLAIN_LAST = {"call": 5, "jmp": 2}
JUMPS_A_LINE = 8

# Plain branches by pointer, each run before any program: the function they are in (Linux's ANNOTATE_RETPOLINE_SAFE).
PLAIN_ALLOWED = {
    "kernelMain": "the boot's move to its own stack (cpuSwitchStack)",
    "trampolineLong": "another core's first call into the kernel",
}

# The branches the boot can rewrite.
BRANCHES = {POINTER_THUNK: {"call", "jmp"}, RETURN_THUNK: {"jmp"}}

# The returns all others jump to (Linux's ANNOTATE_UNRET_SAFE): the shared one, Zen 1 and 2's (arch/zen2_return.S). Zen
# 3 and 4's lies in read-only data, not disassembled.
RETURNS_ALLOWED = {RETURN_THUNK, "retbleedReturn", "zen2SafeReturn"}

RELOCATION = re.compile(r"^([0-9a-f]+)\s+[0-9a-f]+\s+(\S+)\s+[0-9a-f]+\s+(\S+)(?:\s+([-+])\s+([0-9a-f]+))?\s*$", re.M)
FUNCTION = re.compile(r"^[0-9a-f]+ <(.+)>:$")
INSTRUCTION = re.compile(r"^\s*([0-9a-f]+):\s+(.*)$")
PLAIN = re.compile(r"\b(?:call|jmp)[a-z]*\s+\*")
PLAIN_RETURN = re.compile(r"^(?:rep[a-z]*\s+)?ret[a-z]*\b")
TO_THUNK = re.compile(rf"\b(call[a-z]*|j[a-z]+)\s+0x[0-9a-f]+ <({POINTER_THUNK}|{RETURN_THUNK})>\s*$")


class PlacesError(Exception):
    pass


# The places by the linker's record, from llvm-readelf -r: a branch is PLT32; PC32 is the patching taking the thunk's
# address.
def recorded_places(relocations, thunk):
    places = set()
    for offset, kind, symbol, sign, addend in RELOCATION.findall(relocations):
        if symbol == thunk and kind == "R_X86_64_PLT32" and (sign, addend) == ("-", "4"):
            places.add(int(offset, 16) - DISTANCE_AT)
    return places


# The same by the instructions, from llvm-objdump -d: for each thunk its places, each with its instruction's name; then
# the plain branches by pointer and the plain returns not allowed, each "function: text".
def read_code(code):
    places = {thunk: {} for thunk in SECTIONS}
    branches, returns = [], []
    function = ""
    for line in code.splitlines():
        if match := FUNCTION.match(line):
            function = match[1]
        elif match := INSTRUCTION.match(line):
            text = f"{function}: {' '.join(line.split())}"
            if to_thunk := TO_THUNK.search(line):
                places[to_thunk[2]][int(match[1], 16)] = to_thunk[1].removesuffix("q")
            elif PLAIN.search(match[2]) and function not in PLAIN_ALLOWED:
                branches.append(text)
            elif PLAIN_RETURN.match(match[2]) and function not in RETURNS_ALLOWED:
                returns.append(text)
    return places, branches, returns


# For each thunk, its places and their instructions' names.
def find_places(relocations, code):
    places, branches, returns = read_code(code)
    if branches or returns:
        raise PlacesError("plain calls or jumps by pointer, or plain returns, which a program could steer (in assembly "
                          "use CALL_R11 and RETURN, arch/asm.h; many in C: objects older than the flags, make clean):\n"
                          + "\n".join(branches + returns))
    for thunk, read in places.items():
        recorded = recorded_places(relocations, thunk)
        if recorded != read.keys():
            raise PlacesError("the linker's record and the instructions differ at "
                              + ", ".join(hex(place) for place in sorted(recorded ^ read.keys())[:8]))
        if others := set(read.values()) - BRANCHES[thunk]:
            raise PlacesError(f"{thunk} reached by {', '.join(sorted(others))}, which the boot cannot rewrite")
        if not recorded:
            raise PlacesError(f"no branches to {thunk}: built without its flag?")
    return places


# How many plain branches by pointer would end in a cache line's first half, where ITS reaches.
def count_in_first_half(places):
    return sum((place + PLAIN_LAST[name]) % 64 < 32 for place, name in places.items())


def assembly(places, code_start):
    lines = -(-count_in_first_half(places[POINTER_THUNK]) // JUMPS_A_LINE)
    text = "// Made by tools/thunk_places.py: the branches to the thunks (arch/thunk_places.h).\n"
    for thunk, section in SECTIONS.items():
        text += f'    .section {section}, "a", @progbits\n'
        text += "".join(f"    .long {CODE_START} + {place - code_start:#x} - .\n" for place in sorted(places[thunk]))
    return text + (
        "// The jumps against ITS (arch/retpoline.h), in cache lines' second halves.\n"
        '    .section .its_jumps, "ax", @progbits\n'
        "    .balign 64, 0xcc\n"
        f"    .rept {lines}\n"
        "    .skip 32, 0xcc\n"
        f"    .rept {JUMPS_A_LINE}\n"
        "    jmp *%r11\n"
        "    int3\n"
        "    .endr\n"
        "    .endr\n")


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
