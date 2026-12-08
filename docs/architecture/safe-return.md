# The safe return

Covers: `src/arch/safe_return.S`, `src/arch/safe_return.h`, `src/arch/zen2_return.S`, `src/arch/zen2_return.h`, `src/init/safe_return_test.c`, `src/init/safe_return_test.h`, `tests/safe_return_test.c`, `tests/zen2_return_test.c`

When a function ends, the CPU guesses where it returns to. On AMD's Zen 1 to 4 a program can plant a false guess, so the kernel briefly runs code of the program's choosing (SRSO, or Inception; on Zen 1 and 2 also Retbleed). Automatic IBRS does not stop it. Linux's answer is safe RET: every guess is made wrong in a harmless way.

| CPU | Every return becomes (`enum ReturnForm`) |
|---|---|
| Zen 3 and 4 (family 19h) | Safe RET, its partner at a chosen address |
| Zen 1 and 2, two threads a core | Safe RET, inside another instruction |
| Zen 1 and 2, one thread a core | Retbleed's untrained return, as SRSO needs the second thread |
| Any of them, IBPB at entry asked for | Plain |

## Zen 3 and 4

Every return in the kernel jumps to a thunk:

```
safeReturnThunk:     call safeReturnSequence  ; the CPU expects to come back here,
                     ud2                      ; so its guess runs into a trap
safeReturnSequence:  leaq 8(%rsp), %rsp       ; that call's return address dropped
                     ret                      ; to where the function was called from
```

That last `ret` could be poisoned too. So each entry from user mode first calls a partner, the untraining, which shares its slot in the branch predictor and throws out what a program left there (`UNTRAIN_RETURNS`, `arch/asm.h`). NMIs, #DB, #DF and #MC from the kernel call it too, as they may come before an entry has.

## Two addresses

The two share a slot only if bits 2, 8, 14 and 20 of their addresses are clear in the untraining and set in the safe return. Limine slides the kernel in 4 KiB steps, which would change bits 14 and 20.

- **A stretch of their own:** 2 MiB, aligned, in the top 2 GiB (`layoutSafeReturn`). Both lie in one page of the image, mapped twice: at the stretch's start and `0x104000` further.
- **Its place is random,** one of over 1,000 and apart from the kernel's slide, so the page is no fixed target. `nokaslr` takes the first free one. Linux slides its whole kernel in 2 MiB steps instead, which here would leave 512 times fewer places for it.
- **Read-only data in the image,** so only the two mappings can run it, and only on a CPU that needs them.
- **The bytes are Linux's,** lengths too: the untraining's jump must sit where the safe return's `ret` does.

## Zen 1 and 2

Here the same bytes are read in two ways. Retbleed's:

```
f6 c3 cc     from the first byte:   test $0xcc, %bl   ; what an entry from user mode runs
   c3 cc     from the second:       ret; int3         ; what every return jumps to
```

Running the first, the CPU finds no branch where a program planted one, and drops the guess. Safe RET hides its `lea` and `ret` the same way, in the number of a `movabs` into rax.

- **The return must start a 64-byte cache line.** The kernel's slide keeps that, so this is ordinary kernel code.
- **The bytes are Linux's** (`retbleed_untrain_ret`, `srso_untrain_ret`).
- **STIBP stays on** (`speculation.md`), or the core's other thread could plant the guess again.
- **Zen 2 has a switch too:** a bit in MSR `0xc00110e3` stops it guessing branches where the code has none. Each core sets it at its start, whatever the settings, as Linux; not in a virtual machine.

## IBPB at entry

`retbleed=ibpb` or `spec_rstack_overflow=ibpb` drops every branch guess at each entry instead, programs' own too: slow, so only when asked for. Then the return predictor is filled with calls, as some CPUs' IBPB leaves it. Linux asks CPUID whether to; here it is always done, being small beside the IBPB.

An IBPB without SRSO's microcode leaves returns' guesses, so with `retbleed=ibpb` safe RET then stays on as well.

## An interrupt in between

The trick holds only if nothing runs between the thunk's call and the `ret`. An interrupt there would leave the `ret` to be guessed afresh. So an entry from the kernel looks at where it came from, and if that is one of the two instructions, finishes the return in the saved frame (`FIX_SAFE_RETURN`). An NMI does so before its frame is looked at or copied, as in Linux.

With page-table isolation an NMI may come on the program's table, so the code lies with the entries and takes the address from RIP, not from memory.

## At boot

The defence is chosen with the others (`speculation.md`), Zen 3 and 4's pages mapped with the kernel's tables, and the entries and all returns rewritten with the other patches (`code-patching.md`, `retpolines.md`). Retpolines end in a return, which is rewritten too: Zen 1 to 3 use both. A call trace names Zen 3 and 4's stretch `safeReturn`.

The log names what the returns really jump to, read from the code: `patch: 1039 returns: safe RET, Zen 1 and 2's, by zen2ReturnThunk+0x0/0x7`.

Without SRSO's microcode it is used all the same, as in Linux, and reported as `Vulnerable: Safe RET, no microcode`.

## Cost

- **On Zen 1 to 4** it grows with the kernel's returns, each guessed wrong on purpose (Retbleed's are guessed as usual), and with entries, one call each. Not yet measured. A program's own code pays nothing, but for STIBP.
- **Elsewhere** a NOP at each entry, the same one for every form, and one page and some 200 bytes of the image.

## Tests

- **`tests/safe_return_test.c`:** the four bits, Linux's bytes, the rest of the page int3.
- **`tests/zen2_return_test.c`:** the cache lines, Linux's bytes, each run and coming back with the stack even. The place, the rewritten returns and the choice: `tests/layout_test.c`, `tests/returns_test.c`, `tests/patch_test.c`, `tests/speculation_test.c`.
- **`boot-safe-return-test`, `boot-safe-return-pti-test`, `boot-zen2-return-test`, `boot-zen2-return-pti-test`:** threads and programs on safe returns, without and with isolation. `test-safe-return` puts an interrupt and an NMI exactly at each instruction: one is left waiting, and an IRET to the instruction lets it in there.
- **`boot-untrain-test`, `boot-ibpb-test`:** threads and programs with Retbleed's return, then with IBPB at entry.
- **Not shown by QEMU,** which does not guess: that an attack fails. On a real Zen 4 the counters `0xc8` (returns) and `0xc9` (returns mispredicted) must agree in the kernel, Linux's check.
