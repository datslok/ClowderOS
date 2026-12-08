#include "arch/syscall.h"

#include "arch/cpu_flaws.h"
#include "arch/pcid.h"
#include "arch/per_core.h"
#include "arch/sections.h"

// Read by syscall_entry.S through GS, so not static: the top of the running thread's stack (Linux's
// cpu_current_top_of_stack), and the user's stack pointer while the entry has no register to keep it in (Linux's
// scratch, the TSS's sp2).
PER_CORE uintptr_t syscallStackTop;
PER_CORE uint64_t syscallUserStack;
PER_CORE uint64_t ibrsValue;
// This core's TSS, whose RSP0 interrupts from user mode switch to.
PER_CORE static struct Tss *coreTss;

static_assert(IBRS_ON == SPEC_CTRL_IBRS);
RO_AFTER_INIT uint32_t ibrsRegister = MSR_SPEC_CTRL;

void ibrsSetCoreValue(uint64_t value) {
    THIS_CORE(ibrsValue) = value;
}

uint64_t ibrsCoreValue(void) {
    return THIS_CORE(ibrsValue);
}

bool entryIstGs;
RO_AFTER_INIT bool entryIsolated;

void entryIstHoldsGs(void) {
    entryIstGs = true;
}

static void setSyscallEntry(void) {
    cpuWriteMsr(MSR_LSTAR, (uintptr_t)(entryIsolated ? syscallEntryIsolated : syscallEntry));
}

// The isolated entries' word saying whether a switch to the kernel's table keeps the TLB (CORE_TABLES_RSP1).
static void setKeepTlb(void) {
    THIS_CORE(coreTss)->rsp[1] = pcidCpu.pcid ? CR3_KEEP_TLB : 0;
}

// The boot core's syscallStartCore came before PCID was decided.
void entryIsolate(void) {
    entryIsolated = true;
    setKeepTlb();
    setSyscallEntry();
}

void syscallStartCore(struct Tss *tss, bool intel) {
    THIS_CORE(coreTss) = tss;
    setKeepTlb();
    cpuWriteMsr(MSR_EFER, cpuReadMsr(MSR_EFER) | EFER_SYSCALL);
    cpuWriteMsr(MSR_STAR, SYSCALL_STAR);
    setSyscallEntry();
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
    if (!entryIsolated) {
        THIS_CORE(coreTss)->rsp[0] = top;
    }
}

void syscallReturnToUser(struct InterruptFrame *frame) {
    if (entryIsolated) {
        entryReturnToUserIsolated(frame);
    }
    entryReturnToUser(frame);
}
