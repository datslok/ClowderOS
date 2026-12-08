"""Tests of tools/thunk_places.py, which lists the kernel's branches to the thunks.

Run from the repo root: python -I tools/test_thunk_places.py (docs/architecture/retpolines.md)
"""

import sys
import unittest
from pathlib import Path

TOOLS_FOLDER = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS_FOLDER))

import thunk_places  # noqa: E402
from thunk_places import POINTER_THUNK, RETURN_THUNK  # noqa: E402

KERNEL = TOOLS_FOLDER.parent / "build/whisker.elf"

# A call at 0x1010, a jump at 0x1030 and a return at 0x1036, as llvm-readelf and llvm-objdump print them, between lines
# of no interest.
RELOCATIONS = """
Relocation section '.rela.text' at offset 0x9d1f8 contains 4 entries:
    Offset             Info             Type               Symbol's Value  Symbol's Name + Addend
ffffffff80001012  0000037200000004 R_X86_64_PLT32         ffffffff80001040 __x86_indirect_thunk_r11 - 4
ffffffff80001021  0000037300000004 R_X86_64_PLT32         ffffffff80001080 memcpy - 4
ffffffff80001032  0000037200000004 R_X86_64_PLT32         ffffffff80001040 __x86_indirect_thunk_r11 - 4
ffffffff80001038  0000037400000004 R_X86_64_PLT32         ffffffff80001060 __x86_return_thunk - 4
"""
CODE = """
ffffffff80001000 <queue>:
ffffffff80001010:      \tcallq\t0xffffffff80001040 <__x86_indirect_thunk_r11>
ffffffff80001020:      \tcallq\t0xffffffff80001080 <memcpy>
ffffffff80001030:      \tjmp\t0xffffffff80001040 <__x86_indirect_thunk_r11>
ffffffff80001036:      \tjmp\t0xffffffff80001060 <__x86_return_thunk>
"""
PLACES = {POINTER_THUNK: {0xFFFFFFFF80001010: "call", 0xFFFFFFFF80001030: "jmp"},
          RETURN_THUNK: {0xFFFFFFFF80001036: "jmp"}}


def with_instruction(function, text):
    return CODE + f"\nffffffff80002000 <{function}>:\nffffffff80002004:      \t{text}\n"


def with_relocation(thunk, kind="PLT32"):
    return RELOCATIONS + f"ffffffff80002006  0000037200000004 R_X86_64_{kind}         ffffffff80001040 {thunk} - 4\n"


class FindPlaces(unittest.TestCase):
    def refused(self, words, relocations=RELOCATIONS, code=CODE):
        with self.assertRaisesRegex(thunk_places.PlacesError, words):
            thunk_places.find_places(relocations, code)

    def test_branches_start_at_their_prefix(self):
        self.assertEqual(thunk_places.find_places(RELOCATIONS, CODE), PLACES)

    def test_a_plain_branch_by_pointer_is_refused_with_its_function(self):
        for text in ("callq\t*%rax", "jmpq\t*0x8(%rax)", "callq\t*0x6bab1(%rip) # 0x10 <cores+0x10>", "jmp\t*%r11"):
            self.refused("wakeUp: ffffffff80002004: ", code=with_instruction("wakeUp", text))

    def test_the_ones_before_any_program_are_allowed(self):
        for function in thunk_places.PLAIN_ALLOWED:
            self.assertEqual(thunk_places.find_places(RELOCATIONS, with_instruction(function, "callq\t*%rcx")), PLACES)
            self.refused(f"{function}: ffffffff80002004: ", code=with_instruction(function, "retq"))

    # The retpoline's too: Zen 3 needs a safe one there.
    def test_a_plain_return_is_refused_but_those_all_others_jump_to(self):
        for text in ("retq", "ret", "retq\t$0x8", "rep\t\tretq"):
            for function in ("wakeUp", POINTER_THUNK):
                self.refused(f"{function}: ffffffff80002004: ", code=with_instruction(function, text))
        for function in (RETURN_THUNK, "retbleedReturn", "zen2SafeReturn"):
            self.assertEqual(thunk_places.find_places(RELOCATIONS, with_instruction(function, "retq")), PLACES)

    def test_returns_from_interrupts_and_system_calls_are_no_returns(self):
        for text in ("iretq", "sysretq", "lretq"):
            self.assertEqual(thunk_places.find_places(RELOCATIONS, with_instruction("leave", text)), PLACES)

    def test_a_place_only_one_reading_names_is_refused(self):
        self.refused("differ at 0xffffffff80001030", relocations=RELOCATIONS.replace("80001032", "80001012"))
        self.refused("differ at 0xffffffff80001036", relocations=RELOCATIONS.replace("80001038", "80001048"))
        self.refused("differ at 0xffffffff80002004",
                     code=with_instruction("wakeUp", f"jne\t0xffffffff80001040 <{POINTER_THUNK}>"))

    def test_a_branch_the_boot_cannot_rewrite_is_refused(self):
        for thunk, name in ((POINTER_THUNK, "jne"), (RETURN_THUNK, "jne"), (RETURN_THUNK, "callq")):
            self.refused(f"{thunk} reached by {name.removesuffix('q')}", relocations=with_relocation(thunk),
                         code=with_instruction("wakeUp", f"{name}\t0xffffffff80001040 <{thunk}>"))

    def test_a_thunks_address_taken_is_no_place(self):
        for thunk in (POINTER_THUNK, RETURN_THUNK):
            code = with_instruction("patchKernelCode", f"leaq\t0x3ed7f(%rip), %rax     # 0xffffffff80001040 <{thunk}>")
            self.assertEqual(thunk_places.find_places(with_relocation(thunk, "PC32"), code), PLACES)

    def test_no_places_are_refused(self):
        self.refused("without its flag", relocations="", code="")


class Output(unittest.TestCase):
    def test_each_place_is_an_offset_from_its_own_row(self):
        text = thunk_places.assembly(PLACES, 0xFFFFFFFF80001000)
        self.assertIn('.section .retpoline_places, "a", @progbits\n'
                      "    .long kernelCodeStart + 0x10 - .\n    .long kernelCodeStart + 0x30 - .\n"
                      '    .section .return_places, "a", @progbits\n    .long kernelCodeStart + 0x36 - .\n', text)

    # A plain call ends 5 bytes on, a plain jump 2, maybe in the next line.
    def test_branches_ending_in_a_first_half_are_counted(self):
        for name, counted in (("call", [*range(27), *range(59, 64)]), ("jmp", [*range(30), 62, 63])):
            self.assertEqual([at for at in range(64) if thunk_places.count_in_first_half({0x1000 + at: name})], counted)

    def test_eight_jumps_a_line_the_last_one_begun(self):
        for count, lines in ((8, 1), (9, 2)):
            places = {POINTER_THUNK: {0x1000 + 64 * index: "jmp" for index in range(count)}, RETURN_THUNK: {}}
            self.assertIn(f"    .rept {lines}\n    .skip 32, 0xcc\n    .rept 8\n", thunk_places.assembly(places, 0x1000))

    def test_the_codes_start_is_read_from_the_symbols(self):
        symbols = "ffffffff80001234 T kernelCodeStartOther\nffffffff80000000 T kernelCodeStart\n"
        self.assertEqual(thunk_places.code_start(symbols), 0xFFFFFFFF80000000)
        with self.assertRaises(thunk_places.PlacesError):
            thunk_places.code_start("")


# The lists come from a first link: the kernel linked with them must have its branches at the same addresses.
@unittest.skipUnless(KERNEL.is_file(), "the kernel is not built")
class FinalKernel(unittest.TestCase):
    def test_the_lists_name_the_final_kernels_places(self):
        places = thunk_places.read_code(
            thunk_places.run("llvm-objdump", "-d", "--no-show-raw-insn", str(KERNEL)))[0]
        listed = thunk_places.assembly(places, thunk_places.code_start(thunk_places.run("llvm-nm", str(KERNEL))))
        self.assertEqual((KERNEL.parent / "generated/arch/thunk_places.S").read_text(encoding="utf-8"), listed)


if __name__ == "__main__":
    unittest.main()
