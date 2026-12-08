# Calls by pointer, and returns

Covers: `src/arch/retpoline.c`, `src/arch/retpoline.h`, `src/arch/returns.c`, `src/arch/returns.h`, `src/arch/thunk_places.c`, `src/arch/thunk_places.h`, `src/arch/thunks.S`, `tests/retpoline_test.c`, `tests/returns_test.c`, `tests/thunk_code.h`, `tools/thunk_places.py`, `tools/test_thunk_places.py`

When the kernel calls through a pointer, or returns, the CPU guesses the target before it knows it. A program can train that guess, so that the kernel briefly runs code of the program's choosing (Spectre v2 and its relatives). How a call by pointer or a return should look depends on the CPU, so the boot rewrites all 718 calls and jumps by pointer and all 1,039 returns.

## The retpoline

Clang (`-mretpoline-external-thunk`) puts each target in r11 and calls, or jumps to, our thunk, which goes there by a return:

```
__x86_indirect_thunk_r11:
    call 1f            ; the CPU remembers: "returns to the next line"
    int3               ; so a wrong guess stops here
1:  movq %r11, (%rsp)  ; the real return address becomes the target
    ret                ; rewritten for the CPU as every return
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

## Returns

Clang (`-mfunction-return=thunk-extern`) makes each return a 6-byte jump to one shared return, `__x86_return_thunk`. The boot writes a plain `ret` over it, int3 after, on every CPU without ITS, SRSO or AMD's Retbleed. On Zen 1 to 4 each becomes a jump to that CPU's own safe return (`safe-return.md`), which wins over ITS's defence where a setting forces both.

## ITS: the half of the cache line

On some Intel CPUs with enhanced IBRS, before Alder Lake, a return or a branch by pointer whose last byte is in the first 32 bytes of a 64-byte cache line may be guessed from another branch's target (Indirect Target Selection). One in the second half is safe, so there:

- **A return in a first half** (515 of them) keeps its jump to the shared return, which lies in a second half.
- **A plain call or jump by pointer ending in a first half** (362) goes by a `jmp *%r11` in a second half. Each has its own, as in Linux: the CPU guesses by the jump's address, so a shared one would be guessed badly. The build makes them, after all other code, so no memory is ever writable and executable.
- **Retpolines need only the returns' part,** and the LFENCE form turns the defence off, both as in Linux.
- **Where we differ from Linux:** a plain call is padded in front, so it ends at byte 5 of its place. Linux (`cpu_wants_indirect_its_thunk_at`) looks at byte 2, as if unpadded; by that check, 34 of our places would stay in reach and 25 be moved for nothing. Here the byte it really ends at decides.
- **KASLR** slides the kernel by whole pages, so a place's half never changes.

## At boot

With the other patches and by the same rules (`code-patching.md`): every place checked before any write, one store a place, then read back. A list that is empty or disagrees with the code panics, as do too few jumps against ITS or a shared return in its reach, on every CPU, so such a build never waits for one with ITS. `patch: 718 calls and jumps by pointer: plain, 362 moved out of ITS's reach` is logged, and the same for the returns.

## The lists

- **Two links.** The first (`build/whisker-unlisted.elf`) has no lists, but keeps the linker's record of every branch to a thunk (`--emit-relocs`). `tools/thunk_places.py` turns the record into two tables, 4 bytes a place, and the second link adds them. The code lies first in the image, so it does not move.
- **A call by pointer left out would be slower, never open:** it keeps its retpoline. A return left out would keep its jump to the shared return, open under safe RET, so the build fails unless the record and the instructions name the same ones.
- **Plain branches by pointer and plain returns are refused.** The tool also disassembles the code (`llvm-objdump`) and stops the build at one, as Linux's objtool does, or where the instructions and the record differ, or at a branch the boot cannot rewrite (a conditional jump). Two branches are allowed, both run before any program: the boot's move to its own stack and another core's first call. Three returns are, each one that all others jump to: the shared one and Zen 1 and 2's two.
- **In assembly,** `CALL_R11` and `RETURN` (`arch/asm.h`).
- **Objects compiled before the flags** are refused too, as make does not see changed flags: `make clean`.

## Cost

- **Every CPU:** 2.1% more code (309,705 to 316,217 bytes), the target loaded into r11 first, and compare chains for `switch`, as a jump table's jump is guessed too. The list is 2,868 bytes; read-only data still shrank by 572, as the jump tables went.
- **The returns, on every CPU:** 1.8% more code, as each place is 6 bytes instead of 1, a 4 KB list, and 2.9 KB for the jumps against ITS. No more instructions run.
- **With ITS,** one more jump at about half the returns and calls by pointer; not yet measured.
- **With retpolines,** a wrong guess on purpose at each call by pointer; not yet measured.
- **The build:** a second link and about 0.4 s for the tool.

## Tests

- **`tests/retpoline_test.c`, `tests/returns_test.c`:** each form's bytes for places side by side, only the places changed, the check after, each kind of bad list refused with nothing written. Against ITS, a call, a jump and a return at each of a line's 64 offsets, and ten moved ones each with its own jump.
- **`tests/switch_test.c`** runs both thunks: a new thread's start and the switch between stacks go through them.
- **`tools/test_thunk_places.py`:** both readings, plain branches and returns refused, the allowed ones, the jumps counted, and the lists against the finished kernel.
- **Boot tests:** `boot-test` with retpolines, as most others; `boot-patch-all-test` with the LFENCE and `boot-mitigations-off-test` plain, both running user code; `boot-ibrs-pti-test` with ITS's defence forced on, its calls plain as `test-ibrs` stands in for IBRS. QEMU does not guess, so they show that the kernel works, not that an attack fails.
