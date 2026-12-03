# Stopping the cores

Covers: `src/smp/stop.c`, `src/smp/stop.h`, `src/smp/kernel_stop.c`, `src/smp/kernel_stop.h`, `src/lib/bitmap.h`

A panic stops every other core before it writes a line, as Linux's `native_stop_other_cpus` and `stop_this_cpu`. The logic is pure (`src/smp/stop.h`), so the Windows tests run it; the kernel's glue is `src/smp/kernel_stop.c`. Research and sources: `docs/research/NMI_CORES.md`. The cores themselves: `docs/architecture/smp.md`; the panic: `docs/architecture/log.md`.

## How

- **The online cores** are a bitmap (`src/lib/bitmap.h`, words of 64 bits, atomic set and clear), Linux's `cpu_online_mask`: the boot core's bit set when `smpStartCores` makes room for it, each other core setting its own as it comes online. With each core's APIC ID, sized by the possible cores.
- **Who panics:** the first core, by one compare-exchange (`panicClaim`, Linux's `panic_cpu`); a core panicking after it halts with interrupts off, for the first's NMI to stop.
- **The stop:** the first caller only (Linux's `stopping_cpu`) sends `VECTOR_REBOOT` (0xf8, Linux's) to each other online core, one send each rather than Linux's all-but-self shorthand (which Linux too uses only when every present core is online), and waits 1 s on the kernel's clock. Cores left, stuck with interrupts off, get an NMI (unless `nonmi_ipi`) and 10 ms. The panic then writes Linux's `Shutting down cpus with NMI` after its call trace, where Linux's ring holds it: no line is written while other cores run.
- **A stopped core:** interrupts off, its APIC soft-disabled (`apicDisable`, Linux's `disable_local_APIC`), offline and off the wait's mask, halted for good; an NMI still wakes the halt and returns to it. The stopping core turns its own APIC off too. Linux's `mcheck_cpu_clear` is left out: it hands Intel's CMCI banks back for a kexec'd kernel, and there is none.
- **The NMI's handler** (`smp_stop`, first among `NMI_LOCAL`'s) is registered at boot, not at the stop as Linux's, so no handler is added while other cores read the list; it claims an NMI only while another core is stopping the others.
- **Cost:** nothing until a stop; a bit a core in each of the two masks, and an APIC ID.
- **In QEMU,** three halted cores stop at once on the vector; one spinning in a timer's interrupt is stopped by the NMI after the full second.

## Tests

- `tests/smp_stop_test.c`: the vector to the other online cores only, the NMI after 1 s to the deaf ones only, the 10 ms given up, `nonmi_ipi`, the first caller only, the NMI's claim; `tests/bitmap_test.c`; `tests/panic_test.c`: the claim and the NMI line. Ten planted bugs caught, two after a second try (a plant that did not build, a bit past the map's end the test could not tell apart).
- `boot-stop-test` (`test-stop`, `--smp 4`): `1 of 4 cores online after the stop, no NMI needed`; `boot-stop-nmi-test` (with `test-stop-deaf`: CPU 1 spins in a timer event): `some by NMI`, no `Uhhuh`; `boot-panic-stop-test` (`test-panic test-stop-deaf`): `Shutting down cpus with NMI` in the report. Four kernel plants caught there (the NMI never claimed, the vector stopping nothing, cores never marked online, the panic's hook unset).
