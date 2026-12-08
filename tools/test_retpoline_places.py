"""Tests of tools/retpoline_places.py, which lists the kernel's calls and jumps to the retpoline thunk.

Run from the repo root: python -I tools/test_retpoline_places.py (docs/architecture/retpolines.md)
"""

import sys
import unittest
from pathlib import Path

TOOLS_FOLDER = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS_FOLDER))

import retpoline_places  # noqa: E402

KERNEL = TOOLS_FOLDER.parent / "build/whisker.elf"

# A call at 0x1010 and a jump at 0x1030, as llvm-readelf and llvm-objdump print them, between lines of no interest.
RELOCATIONS = """
Relocation section '.rela.text' at offset 0x9d1f8 contains 3 entries:
    Offset             Info             Type               Symbol's Value  Symbol's Name + Addend
ffffffff80001012  0000037200000004 R_X86_64_PLT32         ffffffff80001040 __x86_indirect_thunk_r11 - 4
ffffffff80001021  0000037300000004 R_X86_64_PLT32         ffffffff80001080 memcpy - 4
ffffffff80001032  0000037200000004 R_X86_64_PLT32         ffffffff80001040 __x86_indirect_thunk_r11 - 4
"""
CODE = """
ffffffff80001000 <queue>:
ffffffff80001010:      \tcallq\t0xffffffff80001040 <__x86_indirect_thunk_r11>
ffffffff80001020:      \tcallq\t0xffffffff80001080 <memcpy>
ffffffff80001030:      \tjmp\t0xffffffff80001040 <__x86_indirect_thunk_r11>
"""
PLACES = [0xFFFFFFFF80001010, 0xFFFFFFFF80001030]


def with_branch(function, text):
    return CODE + f"\nffffffff80002000 <{function}>:\nffffffff80002004:      \t{text}\n"


class FindPlaces(unittest.TestCase):
    def refused(self, words, relocations=RELOCATIONS, code=CODE):
        with self.assertRaisesRegex(retpoline_places.PlacesError, words):
            retpoline_places.find_places(relocations, code)

    def test_calls_and_jumps_start_at_their_prefix(self):
        self.assertEqual(retpoline_places.find_places(RELOCATIONS, CODE), PLACES)

    def test_a_plain_branch_by_pointer_is_refused_with_its_function(self):
        for text in ("callq\t*%rax", "jmpq\t*0x8(%rax)", "callq\t*0x6bab1(%rip) # 0x10 <cores+0x10>", "jmp\t*%r11"):
            self.refused("wakeUp: ffffffff80002004: ", code=with_branch("wakeUp", text))

    def test_the_ones_before_any_program_are_allowed(self):
        for function in retpoline_places.PLAIN_ALLOWED:
            self.assertEqual(retpoline_places.find_places(RELOCATIONS, with_branch(function, "callq\t*%rcx")), PLACES)

    def test_a_place_only_one_reading_names_is_refused(self):
        self.refused("differ at 0xffffffff80001030", relocations=RELOCATIONS.replace("80001032", "80001012"))
        self.refused("differ at 0xffffffff80002004",
                     code=with_branch("wakeUp", "jne\t0xffffffff80001040 <__x86_indirect_thunk_r11>"))

    def test_the_thunks_address_taken_is_no_place(self):
        relocations = RELOCATIONS + ("ffffffff80002007  0000037200000002 R_X86_64_PC32          "
                                     "ffffffff80001040 __x86_indirect_thunk_r11 - 4\n")
        code = with_branch("patchKernelCode", "leaq\t0x3ed7f(%rip), %rax     # 0xffffffff80001040 "
                                              "<__x86_indirect_thunk_r11>")
        self.assertEqual(retpoline_places.find_places(relocations, code), PLACES)

    def test_no_places_are_refused(self):
        self.refused("without the retpoline flags", relocations="", code="")


class Output(unittest.TestCase):
    def test_each_place_is_an_offset_from_its_own_row(self):
        text = retpoline_places.assembly(PLACES, 0xFFFFFFFF80001000)
        self.assertIn('.section .retpoline_places, "a", @progbits\n'
                      "    .long kernelCodeStart + 0x10 - .\n    .long kernelCodeStart + 0x30 - .\n", text)

    def test_the_codes_start_is_read_from_the_symbols(self):
        symbols = "ffffffff80001234 T kernelCodeStartOther\nffffffff80000000 T kernelCodeStart\n"
        self.assertEqual(retpoline_places.code_start(symbols), 0xFFFFFFFF80000000)
        with self.assertRaises(retpoline_places.PlacesError):
            retpoline_places.code_start("")


# The list comes from a first link: the kernel linked with it must have its calls and jumps at the same addresses.
@unittest.skipUnless(KERNEL.is_file(), "the kernel is not built")
class FinalKernel(unittest.TestCase):
    def test_the_list_names_the_final_kernels_places(self):
        listed = retpoline_places.assembly(
            sorted(retpoline_places.read_code(
                retpoline_places.run("llvm-objdump", "-d", "--no-show-raw-insn", str(KERNEL)))[0]),
            retpoline_places.code_start(retpoline_places.run("llvm-nm", str(KERNEL))))
        self.assertEqual((KERNEL.parent / "generated/arch/retpoline_places.S").read_text(encoding="utf-8"), listed)


if __name__ == "__main__":
    unittest.main()
