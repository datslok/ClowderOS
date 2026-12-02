// The two old 8259 PICs silenced once the APIC takes interrupts (docs/research/APIC.md), as Linux's i8259.c: moved to
// vectors 0x30-0x3f, so a stray line cannot look like an exception, and every line masked. Never unmasked again: the
// IOAPIC routes the same lines. Cost: a few dozen port writes at boot, nothing after.
#pragma once

// Linux's probe_8259A then init_8259A. When the MADT says the chips exist (PCAT_COMPAT), they are not probed, as
// "Some BIOSes leave the PIC uninitialized and probing fails"; otherwise a mask written must read back, else there
// are none: "Using NULL legacy PIC", false. True when they were found and silenced.
bool pic8259Silence(bool pcatCompat);
