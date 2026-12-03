// The kernel's MTRRs (mm/mtrr.h) on the real CPU: the boot core's read, each other core's copied as it arrives.
#pragma once

// Linux's mtrr_bp_init, from the boot core's PAT setup (Linux's cache_bp_init): its MTRRs read, printed with
// mtrr=debug, before the data read-only after init is sealed.
void mtrrKernelStart(void);

// On a woken core, interrupts off, once its per-core data is in use (the log's lock needs it) and before it writes
// anything the cores share: the boot core's MTRRs copied, what differed kept for mtrrKernelWarn.
void mtrrKernelSyncThisCore(unsigned core);

// Linux's mtrr_state_warn, once every core has started.
void mtrrKernelWarn(void);

// test-mtrr-check: each core compares again after its copy and logs whether it now matches the boot core's.
void mtrrKernelTestCheck(void);
