#include "arch/fpu.h"

#include "arch/cpu.h"
#include "arch/sections.h"
#include "lib/memory.h"

// The legacy area's MXCSR and FCW, and XSAVE's header: its states' bitmap, and the compacted format's.
static constexpr size_t FCW_OFFSET = 0;
static constexpr size_t MXCSR_OFFSET = 24;
static constexpr size_t XSTATE_BV_OFFSET = FPU_LEGACY_SIZE;
static constexpr size_t XCOMP_BV_OFFSET = FPU_LEGACY_SIZE + 8;
// Linux's init values (fpu/core.c, fpstate_init_fxstate): all x87 exceptions masked, 64-bit precision; MXCSR_DEFAULT.
static constexpr uint16_t FCW_DEFAULT = 0x37f;
static constexpr uint32_t MXCSR_DEFAULT = 0x1f80;
// XCOMP_BV's bit 63: the area is in the compacted format.
static constexpr uint64_t XCOMP_BV_COMPACTED = 1ull << 63;
// The first state past the legacy area and header; 0 and 1 live in the legacy area.
static constexpr unsigned FIRST_EXTENDED = 2;

static bool isCompacted(enum FpuMethod method) {
    return method == FPU_XSAVEC || method == FPU_XSAVES;
}

static enum FpuMethod methodFor(const struct FpuCpu *cpu) {
    if (!cpu->xsave) {
        return FPU_FXSAVE;
    }
    if (cpu->xsaves) {
        return FPU_XSAVES;
    }
    if (cpu->xsavec) {
        return FPU_XSAVEC;
    }
    return cpu->xsaveopt ? FPU_XSAVEOPT : FPU_XSAVE;
}

// Linux's xstate_calculate_size: compacted, each enabled state after the last, padded to 64 bytes where CPUID marks
// it; standard, the furthest enabled state's end.
static uint32_t sizeFor(const struct FpuCpu *cpu, uint64_t features, bool compacted) {
    uint32_t size = FPU_LEGACY_SIZE + FPU_HEADER_SIZE;
    for (unsigned state = FIRST_EXTENDED; state < FPU_COMPONENTS; state++) {
        if ((features >> state & 1) == 0) {
            continue;
        }
        if (!compacted) {
            uint32_t end = cpu->offsets[state] + cpu->sizes[state];
            size = end > size ? end : size;
            continue;
        }
        if (cpu->aligned64[state]) {
            size = (size + 63) & ~63u;
        }
        size += cpu->sizes[state];
    }
    return size;
}

struct FpuConfig fpuChoose(const struct FpuCpu *cpu) {
    enum FpuMethod method = methodFor(cpu);
    if (method == FPU_FXSAVE) {
        return (struct FpuConfig){.method = method, .features = FPU_LEGACY_FEATURES, .size = FPU_LEGACY_SIZE};
    }
    uint64_t features = (cpu->supported & FPU_USER_FEATURES) | FPU_LEGACY_FEATURES;
    return (struct FpuConfig){
        .method = method, .features = features, .size = sizeFor(cpu, features, isCompacted(method))};
}

void fpuInitArea(const struct FpuConfig *config, void *area) {
    unsigned char *bytes = area;
    memset(bytes, 0, config->size);
    uint16_t fcw = FCW_DEFAULT;
    uint32_t mxcsr = MXCSR_DEFAULT;
    memcpy(bytes + FCW_OFFSET, &fcw, sizeof(fcw));
    memcpy(bytes + MXCSR_OFFSET, &mxcsr, sizeof(mxcsr));
    if (config->method == FPU_FXSAVE) {
        return;
    }
    uint64_t xstate = FPU_LEGACY_FEATURES;
    uint64_t xcomp = isCompacted(config->method) ? XCOMP_BV_COMPACTED | config->features : 0;
    memcpy(bytes + XSTATE_BV_OFFSET, &xstate, sizeof(xstate));
    memcpy(bytes + XCOMP_BV_OFFSET, &xcomp, sizeof(xcomp));
}

// CPUID: FXSR and XSAVE in leaf 1, the XSAVE variants in leaf 0xD subleaf 1, the states in its others.
static constexpr struct CpuFeature CPU_FXSR = {.leaf = 1, .reg = CPUID_EDX, .bit = 24};
static constexpr struct CpuFeature CPU_XSAVE = {.leaf = 1, .reg = CPUID_ECX, .bit = 26};
static constexpr uint32_t LEAF_XSTATE = 0xd;

void fpuDetect(struct FpuCpu *cpu) {
    *cpu = (struct FpuCpu){.fxsr = cpuHas(CPU_FXSR), .xsave = cpuHas(CPU_XSAVE)};
    if (!cpu->xsave) {
        return;
    }
    struct CpuidResult states = cpuid(LEAF_XSTATE, 0);
    cpu->supported = (uint64_t)states.edx << 32 | states.eax;
    uint32_t variants = cpuid(LEAF_XSTATE, 1).eax;
    cpu->xsaveopt = (variants & 1) != 0;
    cpu->xsavec = (variants >> 1 & 1) != 0;
    cpu->xsaves = (variants >> 3 & 1) != 0;
    for (unsigned state = FIRST_EXTENDED; state < FPU_COMPONENTS; state++) {
        if ((cpu->supported >> state & 1) == 0) {
            continue;
        }
        struct CpuidResult component = cpuid(LEAF_XSTATE, state);
        cpu->sizes[state] = component.eax;
        cpu->offsets[state] = component.ebx;
        cpu->aligned64[state] = (component.ecx >> 1 & 1) != 0;
    }
}

static constexpr uint64_t CR0_MONITOR = 1ull << 1;
static constexpr uint64_t CR0_EMULATE = 1ull << 2;
static constexpr uint64_t CR0_TASK_SWITCHED = 1ull << 3;
static constexpr uint64_t CR0_NUMERIC_ERROR = 1ull << 5;
static constexpr uint64_t CR0_ALIGNMENT_MASK = 1ull << 18;
static constexpr uint64_t CR4_OSFXSR = 1ull << 9;
static constexpr uint64_t CR4_OSXMMEXCPT = 1ull << 10;
static constexpr uint64_t CR4_OSXSAVE = 1ull << 18;
static constexpr uint32_t MSR_XSS = 0xda0;

void fpuStartCore(const struct FpuConfig *config) {
    uint64_t cr0 = cpuReadCr0() & ~(CR0_EMULATE | CR0_TASK_SWITCHED);
    cpuWriteCr0(cr0 | CR0_MONITOR | CR0_NUMERIC_ERROR | CR0_ALIGNMENT_MASK);
    uint64_t cr4 = cpuReadCr4() | CR4_OSFXSR | CR4_OSXMMEXCPT;
    if (config->method != FPU_FXSAVE) {
        cr4 |= CR4_OSXSAVE;
    }
    cpuWriteCr4(cr4);
    if (config->method != FPU_FXSAVE) {
        __asm__ volatile("xsetbv" : : "c"(0), "a"((uint32_t)config->features), "d"((uint32_t)(config->features >> 32)));
    }
    if (config->method == FPU_XSAVES) {
        cpuWriteMsr(MSR_XSS, 0);
    }
    __asm__ volatile("fninit");
}

// Every state XCR0 enables: the instructions save the mask's states that XCR0 has, as Linux's -1 for user states.
static constexpr uint32_t ALL_LOW = UINT32_MAX;
static constexpr uint32_t ALL_HIGH = UINT32_MAX;

void fpuSave(const struct FpuConfig *config, void *area) {
    switch (config->method) {
    case FPU_FXSAVE:
        __asm__ volatile("fxsave64 (%0)" : : "r"(area) : "memory");
        return;
    case FPU_XSAVE:
        __asm__ volatile("xsave64 (%0)" : : "r"(area), "a"(ALL_LOW), "d"(ALL_HIGH) : "memory");
        return;
    case FPU_XSAVEOPT:
        __asm__ volatile("xsaveopt64 (%0)" : : "r"(area), "a"(ALL_LOW), "d"(ALL_HIGH) : "memory");
        return;
    case FPU_XSAVEC:
        __asm__ volatile("xsavec64 (%0)" : : "r"(area), "a"(ALL_LOW), "d"(ALL_HIGH) : "memory");
        return;
    case FPU_XSAVES:
        __asm__ volatile("xsaves64 (%0)" : : "r"(area), "a"(ALL_LOW), "d"(ALL_HIGH) : "memory");
        return;
    }
}

void fpuRestore(const struct FpuConfig *config, const void *area) {
    switch (config->method) {
    case FPU_FXSAVE:
        __asm__ volatile("fxrstor64 (%0)" : : "r"(area) : "memory");
        return;
    case FPU_XSAVE:
    case FPU_XSAVEOPT:
    case FPU_XSAVEC:
        __asm__ volatile("xrstor64 (%0)" : : "r"(area), "a"(ALL_LOW), "d"(ALL_HIGH) : "memory");
        return;
    case FPU_XSAVES:
        __asm__ volatile("xrstors64 (%0)" : : "r"(area), "a"(ALL_LOW), "d"(ALL_HIGH) : "memory");
        return;
    }
}

RO_AFTER_INIT struct FpuConfig fpuKernel;

void fpuStartBoot(bool avx) {
    struct FpuCpu cpu;
    fpuDetect(&cpu);
    cpu.supported &= avx ? UINT64_MAX : FPU_LEGACY_FEATURES;
    fpuKernel = fpuChoose(&cpu);
    fpuStartCore(&fpuKernel);
}

const char *fpuFormatName(const struct FpuConfig *config) {
    if (config->method == FPU_FXSAVE) {
        return "FXSAVE";
    }
    return isCompacted(config->method) ? "compacted" : "standard";
}
