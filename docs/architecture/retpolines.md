# Calls and jumps by pointer

Covers: `src/arch/retpoline.c`, `src/arch/retpoline.h`, `src/arch/retpoline_thunk.S`, `tests/retpoline_test.c`, `tools/retpoline_places.py`, `tools/test_retpoline_places.py`

When the kernel calls through a pointer, the CPU guesses the target before it knows it. A program can train that guess, so that the kernel briefly runs code of the program's choosing (Spectre v2). How a call by pointer should look depends on the CPU, so the boot rewrites all 717 of them.

## The retpoline

Clang (`-mretpoline-external-thunk`) puts each target in r11 and calls, or jumps to, our thunk, which goes there by a return:

```
__x86_indirect_thunk_r11:
    call 1f            ; the CPU remembers: "returns to the next line"
    int3               ; so a wrong guess stops here
1:  movq %r11, (%rsp)  ; the real return address becomes the target
    ret
```

Returns are guessed from the calls the CPU remembers, not from what a program trained. Where that fails (Retbleed), IBRS is chosen instead (`speculation.md`).

## Three forms

Each place is 6 bytes (`-mindirect-branch-cs-prefix` adds one), so every form fits, with Linux's bytes:

| Form | A call | Chosen |
|---|---|---|
| Retpoline | `cs call thunk`, as compiled | Zen 1 to 3, Intel without any IBRS or without Retbleed; `spectre_v2=retpoline`, `eibrs,retpoline` |
| LFENCE | `lfence; call *%r11` | `spectre_v2=retpoline,lfence`, `eibrs,lfence` |
| Plain | `cs cs cs call *%r11`, one instruction | IBRS of any kind, no Spectre v2, `mitigations=off` |

A plain jump is followed by int3, so a CPU running straight on stops there.

**At boot,** with the other patches and by the same rules (`code-patching.md`): every place checked before any write, one store a place, then read back. A list that is empty or disagrees with the code panics. `patch: 717 calls and jumps by pointer: plain` is logged.

## The list

- **Two links.** The first (`build/whisker-unlisted.elf`) has no list, but keeps the linker's record of every branch to the thunk (`--emit-relocs`). `tools/retpoline_places.py` turns the record into a table, 4 bytes a place, and the second link adds it. The code lies first in the image, so it does not move.
- **A place left out would be slower, never open,** as it keeps its retpoline.
- **Plain branches by pointer are refused.** The tool also disassembles the code (`llvm-objdump`) and stops the build at one, as Linux's objtool does, or where the instructions and the record differ. Two are allowed, both run before any program: the boot's move to its own stack and another core's first call.
- **In assembly,** `CALL_R11` (`arch/asm.h`); a new thread's start uses it.
- **Objects compiled before the flags** are refused too, as make does not see changed flags: `make clean`.

## Cost

- **Every CPU:** 2.1% more code (309,705 to 316,217 bytes), the target loaded into r11 first, and compare chains for `switch`, as a jump table's jump is guessed too. The list is 2,868 bytes; read-only data still shrank by 572, as the jump tables went.
- **With retpolines,** a wrong guess on purpose at each call by pointer; not yet measured.
- **The build:** a second link and about 0.4 s for the tool.

## Tests

- **`tests/retpoline_test.c`:** each form's bytes for a call and a jump side by side, only the places changed, the check after, each kind of bad list refused with nothing written.
- **`tests/switch_test.c`** runs the thunk: a new thread's start goes through it.
- **`tools/test_retpoline_places.py`:** both readings, plain branches refused, the allowed ones, and the list against the finished kernel.
- **Boot tests:** `boot-test` with retpolines, as most others; `boot-patch-all-test` with the LFENCE and `boot-mitigations-off-test` plain, both running user code. QEMU does not guess, so they show that the kernel works, not that an attack fails.
