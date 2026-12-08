#include "arch/segments.h"

#include "arch/cpu.h"
#include "arch/interrupt_flag.h"
#include "arch/sections.h"

RO_AFTER_INIT bool segmentsFsGsBase;

void segmentsStartBoot(bool fsGsBase) {
    segmentsFsGsBase = fsGsBase;
    if (fsGsBase) {
        cpuWriteCr4(cpuReadCr4() | CR4_FSGSBASE);
    }
}

// Without FSGSBASE, by MSR, where Linux (save_base_legacy) skips the read and trusts the base arch_prctl last set:
// slower, but always what the CPU holds, and only CPUs from before 2012 come here.
static uint64_t readFsBase(void) {
    if (!segmentsFsGsBase) {
        return cpuReadMsr(MSR_FS_BASE);
    }
    uint64_t base;
    __asm__ volatile("rdfsbase %0" : "=r"(base));
    return base;
}

static void writeFsBase(uint64_t base) {
    if (!segmentsFsGsBase) {
        cpuWriteMsr(MSR_FS_BASE, base);
        return;
    }
    __asm__ volatile("wrfsbase %0" : : "r"(base));
}

// Linux's __rdgsbase_inactive and __wrgsbase_inactive: between two swapgs, faster than IA32_KERNEL_GS_BASE's MSR.
// Interrupts off, and one asm each, so nothing reads a per-core word between; an NMI there sets GS itself.
static uint64_t readGsBase(void) {
    if (!segmentsFsGsBase) {
        return cpuReadMsr(MSR_KERNEL_GS_BASE);
    }
    uint64_t base;
    __asm__ volatile("swapgs\n\t" "rdgsbase %0\n\t" "swapgs" : "=r"(base) : : "memory");
    return base;
}

static void writeGsBase(uint64_t base) {
    if (!segmentsFsGsBase) {
        cpuWriteMsr(MSR_KERNEL_GS_BASE, base);
        return;
    }
    __asm__ volatile("swapgs\n\t" "wrgsbase %0\n\t" "swapgs" : : "r"(base) : "memory");
}

static void loadFsSelector(uint16_t selector) {
    __asm__ volatile("mov %0, %%fs" : : "r"((uint32_t)selector));
}

// Linux's asm_load_gs_index: loading the selector changes the base too, so the user's GS is swapped in for it. The
// mfence is for AMD's K8 (Linux's X86_BUG_SWAPGS_FENCE); on every CPU, as selectors are rarely loaded.
static void loadGsSelector(uint16_t selector) {
    __asm__ volatile("swapgs\n\t" "mov %0, %%gs\n\t" "mfence\n\t" "swapgs" : : "r"((uint32_t)selector) : "memory");
}

static void readSelectors(struct UserSegments *segments) {
    __asm__ volatile("movw %%ds, %0" : "=m"(segments->ds));
    __asm__ volatile("movw %%es, %0" : "=m"(segments->es));
    __asm__ volatile("movw %%fs, %0" : "=m"(segments->fs));
    __asm__ volatile("movw %%gs, %0" : "=m"(segments->gs));
}

void segmentsSave(struct UserSegments *segments) {
    readSelectors(segments);
    segments->fsBase = readFsBase();
    segments->gsBase = readGsBase();
}

// Linux's __switch_to: a selector is loaded unless the core's and the thread's are both 0, as nearly every 64-bit
// program's are (the same number may stand for another descriptor once threads have their own). The core's are read,
// not taken from the thread before: a kernel thread between left the last user thread's. Then the bases, which loading
// a selector changes. No load faults: a program held each selector itself, and every core's GDT has the same user
// segments; a thread's own descriptors (set_thread_area, modify_ldt) will need Linux's fixup.
void segmentsLoad(const struct UserSegments *segments) {
    struct UserSegments core;
    readSelectors(&core);
    if ((core.ds | segments->ds) != 0) {
        __asm__ volatile("mov %0, %%ds" : : "r"((uint32_t)segments->ds));
    }
    if ((core.es | segments->es) != 0) {
        __asm__ volatile("mov %0, %%es" : : "r"((uint32_t)segments->es));
    }
    if ((core.fs | segments->fs) != 0) {
        loadFsSelector(segments->fs);
    }
    if ((core.gs | segments->gs) != 0) {
        loadGsSelector(segments->gs);
    }
    writeFsBase(segments->fsBase);
    writeGsBase(segments->gsBase);
}

uint64_t segmentsReadBase(enum UserBase base) {
    uint64_t flags = cpuInterruptsSave();
    uint64_t value = base == USER_BASE_FS ? readFsBase() : readGsBase();
    cpuInterruptsRestore(flags);
    return value;
}

void segmentsWriteBase(enum UserBase base, uint64_t value) {
    uint64_t flags = cpuInterruptsSave();
    if (base == USER_BASE_FS) {
        loadFsSelector(0);
        writeFsBase(value);
    } else {
        loadGsSelector(0);
        writeGsBase(value);
    }
    cpuInterruptsRestore(flags);
}
