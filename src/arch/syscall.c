#include "arch/syscall.h"

#include "arch/per_core.h"

// Read by syscall_entry.S through GS, so not static: the top of the running thread's stack (Linux's
// cpu_current_top_of_stack), and the user's stack pointer while the entry has no register to keep it in (Linux's
// scratch, the TSS's sp2).
PER_CORE uintptr_t syscallStackTop;
PER_CORE uint64_t syscallUserStack;
// This core's TSS, whose RSP0 interrupts from user mode switch to.
PER_CORE static struct Tss *coreTss;

bool entryClac;
bool entryIstGs;

void entryUseClac(void) {
    entryClac = true;
}

void entryIstHoldsGs(void) {
    entryIstGs = true;
}

void syscallStartCore(struct Tss *tss, bool intel) {
    THIS_CORE(coreTss) = tss;
    cpuWriteMsr(MSR_EFER, cpuReadMsr(MSR_EFER) | EFER_SYSCALL);
    cpuWriteMsr(MSR_STAR, SYSCALL_STAR);
    cpuWriteMsr(MSR_LSTAR, (uintptr_t)syscallEntry);
    // Intel ignores CSTAR, and a TDX guest's write raises #VE: Linux skips it there.
    if (!intel) {
        cpuWriteMsr(MSR_CSTAR, (uintptr_t)syscallEntry32);
    }
    cpuWriteMsr(MSR_SYSCALL_MASK, SYSCALL_FLAGS_MASK);
    // Linux without 32-bit programs: sysenter's segment 0 makes it fault, whatever the firmware left there.
    cpuWriteMsr(MSR_SYSENTER_CS, 0);
    cpuWriteMsr(MSR_SYSENTER_ESP, 0);
    cpuWriteMsr(MSR_SYSENTER_EIP, 0);
}

void syscallSetStack(uintptr_t top) {
    THIS_CORE(syscallStackTop) = top;
    THIS_CORE(coreTss)->rsp[0] = top;
}
